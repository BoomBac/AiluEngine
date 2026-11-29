"""Serial native Editor A/B/A state persistence acceptance.

Run only when the desktop is available. --project must be an isolated fixture under TestArtifacts.
Each Editor exits through its normal --exit-after-frames WM_CLOSE path; source state is only hashed,
never restored or rewritten. Default-profile resolution is checked as a source contract, not by opening
the user's real profile. No automation mutations or private state injection are used after startup.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import time
import traceback


STATE_FILES = ('dock_layout.json', 'EditorConfig.json', 'EngineConfig.json', 'main_widget.json', 'ObjectDetailLayout.json')


def SaveJson(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding='utf-8')


def ReadJson(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def Fingerprint(path):
    return hashlib.sha256(path.read_bytes()).hexdigest() if path.is_file() else None


def Snapshot(profile):
    return {name: FileState(profile / name) for name in STATE_FILES}


def FileState(path):
    if not path.is_file():
        return None
    state = path.stat()
    return dict(sha256=Fingerprint(path), bytes=state.st_size, mtime_ns=state.st_mtime_ns)


def SourceResources(repo, editor):
    # Hash all bytes each time, including file-list additions/deletions. Concurrent template authoring is explicitly excluded.
    paths = {path for directory in (repo / 'Editor', repo / 'Engine/Res') for path in directory.rglob('*') if path.is_file()}
    paths = {path for path in paths if not path.is_relative_to(repo / 'Engine/Res/ProjTemplate')}
    paths.update(path for path in repo.iterdir() if path.is_file())
    paths.update(path for path in editor.parent.iterdir() if path.is_file() and path.suffix.lower() in ('.json', '.ini', '.yaml', '.yml', '.config'))
    return {str(path): FileState(path) for path in sorted(paths)}


def SourceChanges(before, after):
    shared = before.keys() & after.keys()
    return dict(added=sorted(after.keys() - before.keys()), deleted=sorted(before.keys() - after.keys()),
                modified=sorted(path for path in shared if before[path] != after[path]),
                bytes_modified=sorted(path for path in shared if before[path]['sha256'] != after[path]['sha256']),
                rewritten_same_bytes=sorted(path for path in shared if before[path]['sha256'] == after[path]['sha256'] and
                                            before[path]['mtime_ns'] != after[path]['mtime_ns']))


def FixtureNode(node_id, parent, kind, title='', ratio=0.5, vertical=True):
    return dict(_id=node_id, _parent_id=parent, _type=kind, _type_id='Ailu::Editor::' + title if title else 'null',
                _title=title, _window_id=0, _position=[0, 0], _size=[800, 480], _window_state='',
                _window_position=[120, 100], _window_size=[1000, 720], _tab_id='', _flags=16 if parent == 4294967295 else 0,
                _is_vertical_split=vertical, _split_ratio=ratio)


def SeedProfile(repo, profile, label, theme, ratio, scene_path='project://scene/empty.almap'):
    profile.mkdir()
    config = ReadJson(repo / 'Editor/EditorConfig.json')
    config.update(_window_size=[1000, 720], _scene_path=scene_path, _theme_preset=theme)
    SaveJson(profile / 'EditorConfig.json', config)
    engine = ReadJson(repo / 'Editor/EngineConfig.json')
    engine.update(isMultiThreadRender=False, enable_graphics_job=False, _enable_vsync=label == 'A')
    SaveJson(profile / 'EngineConfig.json', engine)
    widget = ReadJson(repo / 'Editor/Res/UI/main_widget.json')
    widget['_name'] = 'IsolationProfile' + label
    SaveJson(profile / 'main_widget.json', widget)
    nodes = [FixtureNode(1005, 4294967295, 0, ratio=ratio, vertical=False),
             FixtureNode(1007, 1005, 1), FixtureNode(1000, 1007, 2, 'SceneView'), FixtureNode(1008, 1007, 2, 'PlaceActor'),
             FixtureNode(1006, 1005, 0, ratio=0.7), FixtureNode(1001, 1006, 0),
             FixtureNode(1002, 1001, 2, 'OutputWindow'), FixtureNode(1003, 1001, 2, 'ObjectDetail'),
             FixtureNode(1004, 1006, 2, 'AssetBrowser')]
    nodes[1]['_tab_id'] = '0'
    nodes[6]['_title'] = 'Output'
    SaveJson(profile / 'dock_layout.json', dict(_node_data=nodes))


def Semantics(profile):
    layout = ReadJson(profile / 'dock_layout.json')
    nodes = layout['_node_data']
    root = next(node for node in nodes if node['_id'] == 1005)
    return dict(theme=ReadJson(profile / 'EditorConfig.json')['_theme_preset'],
                vsync=ReadJson(profile / 'EngineConfig.json')['_enable_vsync'],
                widget=ReadJson(profile / 'main_widget.json')['_name'], ratio=root['_split_ratio'],
                node_types=sorted(node['_type_id'] for node in nodes))


def CheckDefaultSourceContract(repo):
    app = (repo / 'Editor/Src/EditorApp.cpp').read_text(encoding='utf-8-sig')
    main = (repo / 'Editor/Src/EditorMain.cpp').read_text(encoding='utf-8-sig')
    recent = (repo / 'Editor/Src/Launcher/ProjectBrowser.cpp').read_text(encoding='utf-8-sig')
    checks = dict(default_outside_checkout='RecentProjectStore::DefaultPath().parent_path() / L"Editor"' in app,
                  default_uses_known_local_app_data='SHGetKnownFolderPath(FOLDERID_LocalAppData' in recent,
                  explicit_directory_normalized='editor_user_dir = std::filesystem::absolute(' in main,
                  explicit_directory_applies_before_initialization='launcher_config_dir = editor_user_dir;' in main,
                  legacy_editor_config_is_seed='s_editor_config_seed = seed(L"EditorConfig.json")' in app,
                  editor_config_writes_profile='ar.Save(s_editor_config_path)' in app)
    assert all(checks.values()), checks
    return dict(level='source_contract', checks=checks,
                limitation='Does not launch or alter the actual default user profile; runtime A/B/A uses explicit profiles.')


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--editor', type=Path, required=True)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--frames', type=int, default=30)
    parser.add_argument('--timeout', type=int, default=240)
    parser.add_argument('--graphics', choices=['windowed', 'hidden-compat'], default='windowed')
    args = parser.parse_args()
    repo = Path(__file__).resolve().parents[1]
    artifacts = Path('F:/AiluEngine/TestArtifacts').resolve()
    output, project, editor = args.output.resolve(), args.project.resolve(), args.editor.resolve()
    assert output.is_relative_to(artifacts) and project.is_relative_to(artifacts), 'Use isolated output and project fixture on F: TestArtifacts'
    assert project.is_file() and editor.is_file() and args.frames >= 3
    output.mkdir(parents=True, exist_ok=False)
    protected = [repo / path for path in ('Editor/dock_layout.json', 'Editor/EditorConfig.json', 'Editor/EngineConfig.json',
                 'Editor/Res/UI/main_widget.json', 'Editor/ObjectDetailLayout.json', 'ObjectDetailLayout.json')]
    protected += [editor.parent / 'EditorConfig.json', editor.parent / 'EngineConfig.json']
    before = {str(path): Fingerprint(path) for path in protected}
    resources_before = SourceResources(repo, editor)
    SaveJson(output / 'source-resources-before.json', resources_before)
    report = dict(status='RUNNING', cases=[], source_before=before, binary=dict(editor=str(editor), sha256=Fingerprint(editor)), runs=[])
    report['resource_guard'] = dict(roots=['Editor/**', 'Engine/Res/**', 'checkout root direct files', 'executable adjacent configuration'],
                                   excluded=['Engine/Res/ProjTemplate/** (concurrent template authoring)'],
                                   baseline_file_count=len(resources_before),
                                   hash_policy='full SHA256, size and mtime_ns before/after every native process; equal-byte rewrites also fail')
    SaveJson(output / 'result.json', report)
    try:
        report['default_resolution'] = CheckDefaultSourceContract(repo)
        a, b = output / 'profile-a', output / 'profile-b'
        startup_scene = ReadJson(project).get('_startup_scene', '')
        assert startup_scene, 'Fixture project must declare a valid startup scene'
        SeedProfile(repo, a, 'A', 'Dark', 0.38, startup_scene)
        SeedProfile(repo, b, 'B', 'Light', 0.63, startup_scene)
        a_first = None
        for label, profile, other in [('A-first', a, b), ('B-first', b, a), ('A-reopen', a, b)]:
            run_dir = output / label
            run_dir.mkdir()
            peer_before = Snapshot(other)
            own_before = Snapshot(profile)
            source_before_run = SourceResources(repo, editor)
            SaveJson(run_dir / 'source-resources-before.json', source_before_run)
            assert source_before_run == resources_before, 'Protected source resources changed before launch; rerun from a frozen source baseline'
            started_ns = time.time_ns()
            command = [str(editor), str(project), '--editor-user-dir', str(profile), '--exit-after-frames', str(args.frames), '--graphics', args.graphics]
            record = dict(name=label, command=command, peer_before=peer_before, own_before=own_before)
            report['runs'].append(record)
            SaveJson(output / 'result.json', report)
            with (run_dir / 'stdout.log').open('w', encoding='utf-8') as stdout, (run_dir / 'stderr.log').open('w', encoding='utf-8') as stderr:
                process = subprocess.Popen(command, cwd=profile, stdout=stdout, stderr=stderr)
                record['pid'] = process.pid
                try:
                    record['exit_code'] = process.wait(timeout=args.timeout)
                except subprocess.TimeoutExpired:
                    process.terminate()
                    process.wait(timeout=15)
                    record['forced_stop'] = True
                    raise TimeoutError(f'{label} did not close normally')
            assert record['exit_code'] == 0, record
            source_after_run = SourceResources(repo, editor)
            SaveJson(run_dir / 'source-resources-after.json', source_after_run)
            record['source_resource_changes'] = SourceChanges(source_before_run, source_after_run)
            assert source_after_run == source_before_run, record['source_resource_changes']
            record['own_after'], record['peer_after'] = Snapshot(profile), Snapshot(other)
            assert record['peer_after'] == peer_before, f'{label} modified the other profile'
            assert all(record['own_after'].values()), f'{label} did not persist all five state files'
            # Timestamps plus parseable outputs prove normal close wrote this run, rather than accepting seeded bytes as evidence.
            record['state_mtime_ns'] = {name: (profile / name).stat().st_mtime_ns for name in STATE_FILES}
            assert all(value >= started_ns for value in record['state_mtime_ns'].values()), record['state_mtime_ns']
            for name in STATE_FILES:
                ReadJson(profile / name)
            record['semantic_state'] = Semantics(profile)
            expected_theme = 'Light' if profile == b else 'Dark'
            assert record['semantic_state']['theme'] == expected_theme, record['semantic_state']
            assert record['semantic_state']['widget'] == ('IsolationProfileB' if profile == b else 'IsolationProfileA')
            expected_ratio = 0.63 if profile == b else 0.38
            assert abs(record['semantic_state']['ratio'] - expected_ratio) < 0.005, record['semantic_state']
            assert record['semantic_state']['vsync'] == (profile == a), record['semantic_state']
            if label == 'A-first':
                a_first = record['semantic_state']
            if label == 'A-reopen':
                assert record['semantic_state'] == a_first, 'Reopening A changed persisted profile semantics'
            log = profile / 'FileAppender_log.txt'
            if log.exists():
                (run_dir / 'engine.log').write_bytes(log.read_bytes())
                assert b'ASSERT FAILED' not in log.read_bytes(), 'Editor runtime assertion'
            for name in STATE_FILES:
                (run_dir / name).write_bytes((profile / name).read_bytes())
            report['cases'].append(dict(name=label, status='PASS', normal_close=True, peer_unchanged=True, all_state_persisted=True))
            SaveJson(output / 'result.json', report)
        report['status'] = 'PASS'
    except Exception:
        report['status'] = 'FAIL'
        report['error'] = traceback.format_exc()
        raise
    finally:
        report['source_after'] = {str(path): Fingerprint(path) for path in protected}
        resources_after = SourceResources(repo, editor)
        SaveJson(output / 'source-resources-after.json', resources_after)
        report['source_resource_changes'] = SourceChanges(resources_before, resources_after)
        report['source_unchanged'] = report['source_after'] == before and resources_after == resources_before
        if not report['source_unchanged']:
            report['status'] = 'FAIL'
            report['source_changes'] = [path for path in before if before[path] != report['source_after'][path]]
        SaveJson(output / 'result.json', report)
        assert report['source_unchanged'], report.get('source_changes')
    print(json.dumps(dict(status=report['status'], output=str(output), cases=len(report['cases']))))


if __name__ == '__main__':
    Main()
