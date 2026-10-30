"""Numeric/visual checks for an EditorWorkspaceAcceptance run directory."""
import argparse
import glob
import json
from pathlib import Path

from PIL import Image


def FindScreenshot(root, phase, label):
    matches = glob.glob(str(root / phase / label / '*' / 'window_0000.png'))
    assert matches, (phase, label)
    return Path(matches[0])


def Rect(widgets, name):
    for widget in widgets:
        if widget['name'] == name:
            return widget['rect']
    raise AssertionError(name)


def Near(value, expected, tolerance):
    return abs(value - expected) <= tolerance


def CheckLayoutFile(path, expected_titles):
    data = json.loads(path.read_text())
    nodes = data['_node_data']
    titles = {node['_title'] for node in nodes}
    assert nodes, path
    for title in expected_titles:
        assert title in titles, (path, title, sorted(titles))
    roots = [node for node in nodes if node['_parent_id'] == 0xFFFFFFFF]
    assert roots, path
    assert any(root['_flags'] & 48 == 48 for root in roots), (path, roots)
    types = {node['_type_id'] for node in nodes}
    for type_name in ['Ailu::Editor::WorldOutline', 'Ailu::Editor::PlaceActor', 'Ailu::Editor::OutputWindow',
                      'Ailu::Editor::SceneView', 'Ailu::Editor::GameView', 'Ailu::Editor::AssetBrowser',
                      'Ailu::Editor::ObjectDetail']:
        assert type_name in types, (path, type_name)
    return dict(path=str(path), nodes=len(nodes), root_count=len(roots), titles=sorted(titles))


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    root = args.output
    phases = {phase: json.loads((root / phase / 'result.json').read_text()) for phase in ('fresh', 'existing', 'reset')}
    report = dict(status='PASS', phases={}, screenshots={}, pixels={}, layouts={})

    for phase, result in phases.items():
        assert result['status'] == 'PASS', phase
        report['phases'][phase] = dict(pid=result['pid'], dpi=result['dpi'],
                                       screenshots=len(result['screenshots']))
        for label, path in result['screenshots'].items():
            image = Image.open(path)
            image.verify()
            with Image.open(path) as image:
                report['screenshots'][f'{phase}/{label}'] = dict(path=path, size=list(image.size))

    fresh = phases['fresh']
    width, height = fresh['fresh_initial_size']
    widgets = fresh['geometry']['fresh_initial']['widgets']
    rail = Rect(widgets, 'EditorToolRail')
    left = Rect(widgets, 'WorldOutline_content')
    right = Rect(widgets, 'ObjectDetail_content')
    scene = Rect(widgets, 'SceneView_content')
    assets = Rect(widgets, 'AssetBrowser_content')
    assert Near(rail[2], 44, 0.5), rail
    assert Near(left[2], 268, 2), left
    assert Near(right[2], 320, 2), right
    assert Near(assets[3] + 32, 244, 2), assets
    assert Near(left[0], 44, 0.5) and Near(right[0] + right[2], width, 2), (left, right, width)
    report['fresh_default'] = dict(size=[width, height], rail=rail, left=left, right=right, scene=scene, assets=assets)

    existing = phases['existing']
    existing_widgets = existing['geometry']['existing_1920x1080']['widgets']
    existing_left = Rect(existing_widgets, 'WorldOutline_content')
    existing_right = Rect(existing_widgets, 'ObjectDetail_content')
    assert not Near(existing_left[2], 268, 2), existing_left
    assert not Near(existing_right[2], 320, 2), existing_right
    report['existing_layout_preserved'] = dict(left=existing_left, right=existing_right)

    reset = phases['reset']
    reset_widgets = reset['geometry']['reset_1920x1080']['widgets']
    reset_left = Rect(reset_widgets, 'WorldOutline_content')
    reset_right = Rect(reset_widgets, 'ObjectDetail_content')
    reset_scene = Rect(reset_widgets, 'SceneView_content')
    reset_assets = Rect(reset_widgets, 'AssetBrowser_content')
    assert Near(reset_left[2], 268, 2), reset_left
    assert Near(reset_right[2], 320, 2), reset_right
    assert Near(reset_assets[3] + 32, 244, 2), reset_assets
    report['reset_default'] = dict(left=reset_left, right=reset_right, scene=reset_scene, assets=reset_assets)

    for phase in ('fresh', 'reset'):
        for label, path in phases[phase]['screenshots'].items():
            if '1280x720' in label or '1600x900' in label:
                with Image.open(path) as image:
                    size = image.size
                assert size[0] in (1280, 1600), (label, size)

    # UI plane color samples: status bar, rail, rail top strip, toolbar, workspace bar.
    sample = FindScreenshot(root, 'reset', 'reset_1920x1080')
    with Image.open(sample) as image:
        pixels = dict(
            status=image.getpixel((10, 1080 - 20))[:3],
            rail=image.getpixel((2, 300))[:3],
            rail_top=image.getpixel((10, 50))[:3],
            toolbar=image.getpixel((1200, 20))[:3],
            workspace_bar=image.getpixel((1500, 50))[:3],
        )
    assert all(Near(actual, expected, 4) for actual, expected in zip(pixels['status'], (28, 27, 24))), pixels
    assert all(Near(actual, expected, 3) for actual, expected in zip(pixels['rail'], (239, 237, 231))), pixels
    assert all(Near(actual, expected, 3) for actual, expected in zip(pixels['rail_top'], (228, 225, 217))), pixels
    assert all(Near(actual, expected, 3) for actual, expected in zip(pixels['toolbar'], (247, 246, 242))), pixels
    assert all(Near(actual, expected, 3) for actual, expected in zip(pixels['workspace_bar'], (228, 225, 217))), pixels
    report['pixels'] = pixels

    report['layouts']['after_fresh'] = CheckLayoutFile(root / 'layout_after_fresh.json',
                                                       ['WorldOutline', 'Place Actor', 'Output',
                                                        'SceneView', 'GameView', 'AssetBrowser', 'ObjectDetail'])
    report['layouts']['after_reset'] = CheckLayoutFile(root / 'layout_after_reset.json',
                                                       ['WorldOutline', 'Place Actor', 'Output',
                                                        'SceneView', 'GameView', 'AssetBrowser', 'ObjectDetail'])
    backup = next(root.glob('dock_layout.backup-*.json'))
    report['layouts']['reset_backup'] = CheckLayoutFile(backup, ['WorldOutline', 'SceneView', 'ObjectDetail'])
    report['reset_backup_path'] = str(backup)
    (root / 'visual-analysis.json').write_text(json.dumps(report, indent=2))
    print(json.dumps(dict(status=report['status'], pixels=report['pixels'],
                          fresh_default=report['fresh_default'], reset_default=report['reset_default']), indent=2))


if __name__ == '__main__':
    Main()
