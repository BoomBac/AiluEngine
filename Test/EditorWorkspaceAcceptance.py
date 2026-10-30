"""M4 workspace/layout acceptance against a live windowed Debug Editor.

The runner starts Editor.exe, waits for .ailu/editor_session.json, runs this
driver, then waits for the WM_CLOSE it posts at the end.

phases:
  existing - user layout loads unchanged, workspace open/restore matrix, then Reset Layout
  reset    - a new process verifies the reset layout persisted across restart
"""
import argparse
import ctypes
from ctypes import wintypes
import json
import struct
import time
from pathlib import Path


SCENE_VIEW = 'Ailu::Editor::SceneView'
OBJECT_DETAIL = 'Ailu::Editor::ObjectDetail'
ASSET_BROWSER = 'Ailu::Editor::AssetBrowser'
WORLD_OUTLINE = 'Ailu::Editor::WorldOutline'


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--phase', choices=['fresh', 'existing', 'reset'], required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    session = json.loads((args.project / '.ailu/editor_session.json').read_text())
    records = []
    user32 = ctypes.windll.user32
    handles = []
    callback_type = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)

    def Find(handle, _):
        pid = wintypes.DWORD()
        user32.GetWindowThreadProcessId(handle, ctypes.byref(pid))
        rect = wintypes.RECT()
        user32.GetClientRect(handle, ctypes.byref(rect))
        if pid.value == session['pid'] and rect.right > 400 and rect.bottom > 300:
            handles.append(handle)
        return True

    user32.EnumWindows(callback_type(Find), 0)
    assert handles, 'Visible Editor main window required'
    handle = handles[0]
    user32.SetWindowPos(handle, 1, -20000, -20000, 0, 0, 0x0011)
    user32.ShowWindow(handle, 8)  # show without activation
    time.sleep(1)
    initial_rect = wintypes.RECT()
    user32.GetWindowRect(handle, ctypes.byref(initial_rect))

    def Rpc(method, arguments=None):
        request = dict(request_id=len(records) + 1, method=method, arguments=arguments or {},
                       context=dict(allow_write=True, allow_destructive=True, caller='M4WorkspaceAcceptance'))
        for attempt in range(30):
            try:
                connection = open(session['pipe_name'], 'r+b', buffering=0)
                break
            except OSError:
                if attempt == 29:
                    raise
                time.sleep(0.1)
        with connection as pipe:
            data = json.dumps(request).encode()
            pipe.write(struct.pack('<I', len(data)) + data)

            def Read(size):
                blob = b''
                while len(blob) < size:
                    chunk = pipe.read(size - len(blob))
                    if not chunk:
                        raise RuntimeError('Disconnected')
                    blob += chunk
                return blob

            result = json.loads(Read(struct.unpack('<I', Read(4))[0]))
        records.append(dict(request=request, result=result))
        (args.output / 'rpc.json').write_text(json.dumps(records, indent=2))
        assert result['success'], result
        return result['data']

    def Resize(width, height):
        assert user32.SetWindowPos(handle, 1, -20000, -20000, width, height, 0x0010)
        time.sleep(2)

    def Capture(label):
        window_rect = wintypes.RECT()
        user32.GetWindowRect(handle, ctypes.byref(window_rect))
        assert window_rect.right < 0 and window_rect.bottom < 0, 'Capture must stay offscreen'
        assert user32.GetForegroundWindow() != handle, 'Capture must not activate the Editor'
        directory = args.output / label
        Rpc('render.capture_window', dict(output_directory=str(directory)))
        for _ in range(100):
            status = Rpc('render.capture_status')
            if status['state'] == 'completed':
                from PIL import Image
                path = next(directory.rglob('*.png'))
                with Image.open(path) as image:
                    image.verify()
                return str(path)
            assert status['state'] not in ['failed', 'cancelled'], status
            time.sleep(0.2)
        raise RuntimeError('Capture timeout')

    def Workspace(action='state', type_name=None):
        arguments = dict(action=action)
        if type_name is not None:
            arguments['type_name'] = type_name
        return Rpc('editor.workspace', arguments)

    def Geometry():
        return Rpc('editor.chrome')

    def Rect(geometry, name):
        for widget in geometry['widgets']:
            if widget['name'] == name:
                return widget['rect']
        return None

    def TransientTabs(state):
        return [tab for tab in state['tabs'] if tab['transient']]

    def AssertWorkspaceTabs(state, count, transient_count, label):
        assert len(state['tabs']) == count, (label, state['tabs'])
        assert len(TransientTabs(state)) == transient_count, (label, state['tabs'])
        if transient_count == 0:
            assert state['main_workspace_active'], (label, state)

    def CheckDefaultGeometry(geometry, width, height, label, detail=None, strict=False):
        rail = Rect(geometry, 'EditorToolRail')
        left = Rect(geometry, 'WorldOutline_content')
        right = Rect(geometry, 'ObjectDetail_content')
        scene = Rect(geometry, 'SceneView_content')
        assets = Rect(geometry, 'AssetBrowser_content')
        assert rail is not None and left and right and scene and assets, (label, [w['name'] for w in geometry['widgets']])
        assert abs(rail[0]) < 0.5 and abs(rail[1] - 40.0) < 0.5, (label, 'rail', rail)
        assert abs(rail[2] - 44.0) < 0.5, (label, 'rail width', rail)
        assert abs(left[0] - 44.0) < 3.0, (label, 'left x', left)
        assert abs(right[0] + right[2] - width) < 4.0, (label, 'right edge', right)
        assert abs(scene[0] - (left[0] + left[2])) < 4.0, (label, 'scene x', scene, left)
        assert abs(scene[0] + scene[2] - right[0]) < 4.0, (label, 'scene right', scene, right)
        asset_total_height = assets[3] + 32.0
        assert abs(assets[1] + assets[3] - (height - 24.0)) < 5.0, (label, 'asset bottom', assets)
        assert scene[1] + scene[3] < assets[1] + 1.0, (label, 'scene/asset overlap', scene, assets)
        if strict:
            assert abs(left[2] - 268.0) < 4.0, (label, 'left width', left)
            assert abs(right[2] - 320.0) < 4.0, (label, 'right width', right)
            assert abs(asset_total_height - 244.0) < 5.0, (label, 'asset height', assets)
        else:
            assert 150.0 < left[2] < 520.0, (label, 'left width', left)
            assert 180.0 < right[2] < 540.0, (label, 'right width', right)
            assert 100.0 < asset_total_height < 420.0, (label, 'asset height', assets)
        if detail is not None:
            detail[label + '_summary'] = dict(rail=rail, left=left, right=right, scene=scene, assets=assets)

    def CheckNoOverlap(geometry, width, height, label):
        rail = Rect(geometry, 'EditorToolRail')
        left = Rect(geometry, 'WorldOutline_content')
        right = Rect(geometry, 'ObjectDetail_content')
        assert rail and left and right, label
        assert rail[0] + rail[2] <= left[0] + 1.0, (label, 'rail/left', rail, left)
        assert left[0] + left[2] <= right[0] + 1.0, (label, 'left/right', left, right)
        assert right[0] + right[2] <= width + 1.0, (label, 'right outside window', right)
        assert rail[1] >= 40.0 - 0.5 and rail[1] + rail[3] <= height - 24.0 + 1.0, (label, 'rail height', rail)

    initial_theme = Rpc('editor.theme')
    initial_state = Rpc('editor.get_state')
    report = dict(pid=session['pid'], phase=args.phase, dpi=user32.GetDpiForWindow(handle),
                  background_offscreen=True, screenshots={}, workspace={}, geometry={},
                  initial_theme=initial_theme['preset'], initial_state=initial_state)
    try:
        Rpc('editor.theme', dict(preset='Light'))
        if args.phase == 'fresh':
            client = wintypes.RECT()
            user32.GetClientRect(handle, ctypes.byref(client))
            initial_size = (client.right - client.left, client.bottom - client.top)
            report['fresh_initial_size'] = list(initial_size)
            initial_geometry = Geometry()
            report['geometry']['fresh_initial'] = initial_geometry
            CheckDefaultGeometry(initial_geometry, initial_size[0], initial_size[1], 'fresh_initial',
                                 report['geometry'], strict=True)
            report['screenshots']['fresh_initial'] = Capture('fresh_initial')
        Resize(1920, 1080)
        state = Workspace()
        assert state['workspace_present'], state
        assert any(tab['title'] == 'Workspace' for tab in state['tabs']), state

        if args.phase == 'existing':
            AssertWorkspaceTabs(state, 1, 0, 'existing initial')
            report['initial_layout_revision'] = state['layout_revision']
            report['geometry']['existing_1920x1080'] = Geometry()
            CheckNoOverlap(report['geometry']['existing_1920x1080'], 1920, 1080, 'existing_1920x1080')
            initial_scene = Rect(report['geometry']['existing_1920x1080'], 'SceneView_content')
            initial_detail = Rect(report['geometry']['existing_1920x1080'], 'ObjectDetail_content')
            assert initial_scene and initial_detail, report['geometry']['existing_1920x1080']
            report['screenshots']['existing_1920x1080'] = Capture('existing_1920x1080')

            opened = Workspace('open', SCENE_VIEW)
            assert opened['action_ok'], opened
            AssertWorkspaceTabs(opened, 2, 1, 'sceneview opened')
            assert any(tab['type_name'] == SCENE_VIEW for tab in TransientTabs(opened)), opened
            report['workspace']['sceneview_open'] = opened
            time.sleep(0.5)
            report['geometry']['workspace_sceneview'] = Geometry()
            report['screenshots']['workspace_sceneview'] = Capture('workspace_sceneview')

            opened_detail = Workspace('open', OBJECT_DETAIL)
            assert opened_detail['action_ok'], opened_detail
            AssertWorkspaceTabs(opened_detail, 3, 2, 'detail opened on top')
            report['workspace']['detail_open'] = opened_detail

            restored_scene = Workspace('restore', SCENE_VIEW)
            assert restored_scene['action_ok'], restored_scene
            AssertWorkspaceTabs(restored_scene, 2, 1, 'sceneview restored')
            report['workspace']['sceneview_restore'] = restored_scene
            time.sleep(0.5)
            report['geometry']['restored_sceneview'] = Geometry()
            restored_scene_rect = Rect(report['geometry']['restored_sceneview'], 'SceneView_content')
            left_rect = Rect(report['geometry']['restored_sceneview'], 'WorldOutline_content')
            assert restored_scene_rect and left_rect, report['geometry']['restored_sceneview']
            assert restored_scene_rect[0] >= left_rect[0] + left_rect[2] - 2, (restored_scene_rect, left_rect)
            assert restored_scene_rect[0] + restored_scene_rect[2] <= 1921, restored_scene_rect
            assert restored_scene_rect[2] > 300 and restored_scene_rect[3] > 300, restored_scene_rect
            report['screenshots']['restored_sceneview'] = Capture('restored_sceneview')

            restored_detail = Workspace('restore', OBJECT_DETAIL)
            assert restored_detail['action_ok'], restored_detail
            AssertWorkspaceTabs(restored_detail, 1, 0, 'detail restored')
            report['workspace']['detail_restore'] = restored_detail
            time.sleep(0.5)
            detail_geometry = Geometry()
            detail_rect = Rect(detail_geometry, 'ObjectDetail_content')
            restored_scene_rect = Rect(detail_geometry, 'SceneView_content')
            assert detail_rect and abs(detail_rect[2] - initial_detail[2]) < 3, (detail_rect, initial_detail)
            assert abs(detail_rect[0] - initial_detail[0]) < 3, (detail_rect, initial_detail)
            assert restored_scene_rect and abs(restored_scene_rect[0] - initial_scene[0]) < 3, \
                (restored_scene_rect, initial_scene)
            assert abs(restored_scene_rect[2] - initial_scene[2]) < 3, (restored_scene_rect, initial_scene)
            report['geometry']['restored_both'] = detail_geometry

            # Repeated open is idempotent; repeated restore reports no remaining workspace item.
            first_open = Workspace('open', ASSET_BROWSER)
            second_open = Workspace('open', ASSET_BROWSER)
            assert first_open['action_ok'] and second_open['action_ok'], (first_open, second_open)
            AssertWorkspaceTabs(second_open, 2, 1, 'asset open twice')
            report['workspace']['asset_open_twice'] = second_open
            first_restore = Workspace('restore', ASSET_BROWSER)
            second_restore = Workspace('restore', ASSET_BROWSER)
            assert first_restore['action_ok'], first_restore
            assert not second_restore['action_ok'], second_restore
            AssertWorkspaceTabs(second_restore, 1, 0, 'asset restored twice')
            report['workspace']['asset_restore_twice'] = second_restore

            # Reset Layout: deferred to the next DockManager::Update, then verified live.
            revision_before = second_restore['layout_revision']
            reset_request = Workspace('reset')
            assert reset_request['action_ok'] and reset_request['reset_pending'], reset_request
            for _ in range(150):
                current = Workspace()
                if not current['reset_pending'] and current['layout_revision'] > revision_before:
                    break
                time.sleep(0.1)
            else:
                raise RuntimeError('Reset Layout did not complete')
            assert current['layout_revision'] > revision_before, current
            assert current['template_active'] and not current['template_user_modified'], current
            report['workspace']['reset'] = current
            report['reset_backup_path'] = current['last_backup_path']
            assert Path(current['last_backup_path']).is_file(), current['last_backup_path']
            time.sleep(0.5)
            report['geometry']['reset_1920x1080'] = Geometry()
            CheckDefaultGeometry(report['geometry']['reset_1920x1080'], 1920, 1080, 'reset_1920x1080',
                                 report['geometry'], strict=True)
            report['screenshots']['reset_1920x1080'] = Capture('reset_1920x1080')
        else:
            AssertWorkspaceTabs(state, 1, 0, 'persisted initial')
            assert state['template_active'] and not state['template_user_modified'], state
            initial_label = f'{args.phase}_1920x1080'
            report['geometry'][initial_label] = Geometry()
            CheckDefaultGeometry(report['geometry'][initial_label], 1920, 1080,
                                 initial_label, report['geometry'], strict=True)
            report['screenshots'][initial_label] = Capture(initial_label)

            opened = Workspace('open', WORLD_OUTLINE)
            assert opened['action_ok'], opened
            AssertWorkspaceTabs(opened, 2, 1, 'worldoutline opened')
            report['workspace']['worldoutline_open'] = opened
            time.sleep(0.5)
            report['screenshots']['workspace_worldoutline'] = Capture('workspace_worldoutline')
            restored = Workspace('restore', WORLD_OUTLINE)
            assert restored['action_ok'], restored
            AssertWorkspaceTabs(restored, 1, 0, 'worldoutline restored')
            report['workspace']['worldoutline_restore'] = restored

        for width, height in [(1600, 900), (1280, 720)]:
            label = f'{args.phase}_{width}x{height}'
            Resize(width, height)
            geometry = Geometry()
            report['geometry'][label] = geometry
            CheckNoOverlap(geometry, width, height, label)
            if args.phase in ('fresh', 'reset'):
                CheckDefaultGeometry(geometry, width, height, label, report['geometry'], strict=True)
            report['screenshots'][label] = Capture(label)

        final_state = Rpc('editor.get_state')
        assert final_state['scene_guid'] == initial_state['scene_guid'], (initial_state, final_state)
        assert final_state['entity_count'] == initial_state['entity_count'], (initial_state, final_state)
        report['final_state'] = final_state
        report['status'] = 'PASS'
    finally:
        (args.output / 'result.json').write_text(json.dumps(report, indent=2))
        user32.SetWindowPos(handle, 1, -20000, -20000, initial_rect.right - initial_rect.left,
                            initial_rect.bottom - initial_rect.top, 0x0010)
        user32.PostMessageW(wintypes.HWND(handle), 0x0010, 0, 0)  # WM_CLOSE, normal shutdown writes layout
    print(json.dumps(dict(status=report.get('status'), phase=args.phase,
                          screenshots=report.get('screenshots', {})), indent=2))


if __name__ == '__main__':
    Main()
