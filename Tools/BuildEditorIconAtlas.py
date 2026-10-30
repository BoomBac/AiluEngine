"""Extract the B1 reference SVGs into a reproducible transparent Editor icon atlas."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import xml.etree.ElementTree as ET
from PIL import Image

ICON_NAMES = (
    "Menu Play Pause Stop ChevronDown Minus Close Workspace Cube Plus Cursor Move Rotate Scale Grid Sun Grip Expand "
    "Search Filter Eye Lock Empty Sphere Plane Cylinder Light Image Tiles Particles Camera AxisGizmo ChevronLeft "
    "ChevronRight Folder File Graph Gamepad Code More Reset"
).split()


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--work', type=Path, required=True)
    parser.add_argument('--browser', type=Path, required=True)
    parser.add_argument('--header', type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    args.work.mkdir(parents=True, exist_ok=False)
    source = args.source.read_text(encoding='utf-8')
    icons = {}
    for match in re.finditer(r'<svg\b.*?</svg>', source, re.S):
        root = ET.fromstring(match.group())
        inner = ''.join(ET.tostring(child, encoding='unicode') for child in root)
        key = (root.get('viewBox', '0 0 24 24'), inner)
        icons.setdefault(key, len(icons))
    if len(icons) != len(ICON_NAMES):
        raise ValueError('Reference SVG set changed; review the semantic name mapping before regenerating.')
    columns, cell, glyph = 8, 64, 48
    width, height = columns * cell, ((len(icons) + columns - 1) // columns) * cell
    parts = [f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}">']
    manifest = dict(source=str(args.source.as_posix()), source_sha256=hashlib.sha256(source.encode()).hexdigest(),
                    width=width, height=height, cell_size=cell, glyph_size=glyph, padding=8, icons=[])
    allowed = {'path', 'rect', 'circle', 'ellipse', 'line', 'polyline', 'polygon', 'g'}
    for (view_box, inner), index in icons.items():
        for element in ET.fromstring('<g>' + inner + '</g>').iter():
            if element.tag not in allowed or any(key.lower().startswith('on') or 'href' in key.lower() for key in element.attrib):
                raise ValueError('Only self-contained SVG geometry is accepted.')
        x, y = (index % columns) * cell + 8, (index // columns) * cell + 8
        parts.append(f'<svg x="{x}" y="{y}" width="{glyph}" height="{glyph}" viewBox="{view_box}" '
                     'fill="none" stroke="white" color="white" stroke-width="1.6" stroke-linecap="round" stroke-linejoin="round">'
                     + inner + '</svg>')
        manifest['icons'].append(dict(name=ICON_NAMES[index], index=index, rect=[x, y, glyph, glyph],
                                      uv=[x / width, y / height, glyph / width, glyph / height],
                                      geometry_sha256=hashlib.sha256((view_box + inner).encode()).hexdigest()))
    parts.append('</svg>')
    svg = ''.join(parts)
    (args.output / 'B1Controls.svg').write_text(svg, encoding='utf-8')
    html = args.work / 'atlas.html'
    html.write_text('<html><body style="margin:0;background:transparent">' + svg + '</body></html>', encoding='utf-8')
    raster = args.work / 'atlas.png'
    command = [str(args.browser), '--headless=new', '--disable-gpu', '--hide-scrollbars', '--no-first-run',
               '--no-default-browser-check', '--disable-background-networking', '--disable-component-update', '--disable-sync',
               '--force-device-scale-factor=1', '--default-background-color=00000000',
               '--user-data-dir=' + str(args.work / 'browser-profile'), f'--window-size={width},{height}',
               '--screenshot=' + str(raster), html.resolve().as_uri()]
    process = subprocess.run(command, capture_output=True, timeout=90)
    (args.work / 'rasterizer.log').write_bytes(process.stdout + process.stderr)
    process.check_returncode()
    with Image.open(raster) as image:
        if image.size != (width, height) or image.mode != 'RGBA':
            raise ValueError(f'Unexpected raster format: {image.size} / {image.mode}')
        if image.getpixel((0, 0))[3] != 0:
            raise ValueError('Atlas background must remain transparent.')
        for icon in manifest['icons']:
            x, y, w, h = icon['rect']
            if image.getchannel('A').crop((x, y, x+w, y+h)).getbbox() is None:
                raise ValueError('Empty icon: ' + icon['name'])
        image.save(args.output / 'B1Controls.png')
    (args.output / 'B1Controls.json').write_text(json.dumps(manifest, indent=2), encoding='utf-8')
    import uuid
    asset = dict(_header=dict(_format_version=1, _guid=str(uuid.uuid5(uuid.NAMESPACE_URL, 'ailuengine://editor/icons/b1-controls')),
                              _asset_type='Ailu::Render::Texture2D', _asset_name='B1Controls'),
                 _file='B1Controls.png',
                 _import_setting=dict(_content='kColor', _is_srgb=True, _generate_mipmap=False, _is_readable=False,
                                      _max_size='k2048x2048', _compression='kNone', _compression_quality='kFast'))
    (args.output / 'B1Controls.alasset').write_text(json.dumps(asset, indent=4), encoding='utf-8')
    enum_lines = [f'        {name} = {index},' for index, name in enumerate(ICON_NAMES)]
    enum_lines += ['        None = 255,', '        Outline = Workspace, Add = Plus, Assets = Folder, Output = File, Settings = Sun, Circle = Sphere']
    header = ('#pragma once\n// Generated by Tools/BuildEditorIconAtlas.py from the B1 reference SVGs.\n'
              'namespace Ailu::Editor\n{\n    enum class EEditorIcon : u32\n    {\n' + '\n'.join(enum_lines) +
              '\n    };\n    inline constexpr u32 kEditorIconAtlasColumns = 8u;\n'
              '    inline constexpr f32 kEditorIconAtlasWidth = 512.0f;\n'
              '    inline constexpr f32 kEditorIconAtlasHeight = 384.0f;\n'
              '    inline constexpr f32 kEditorIconCellSize = 64.0f;\n'
              '    inline constexpr f32 kEditorIconGlyphSize = 48.0f;\n'
              '    inline constexpr f32 kEditorIconPadding = 8.0f;\n}\n')
    args.header.write_text(header, encoding='utf-8', newline='\r\n')
    print(json.dumps(dict(icons=len(icons), size=[width, height], transparent=True)))


if __name__ == '__main__':
    Main()
