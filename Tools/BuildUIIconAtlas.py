"""Rasterize the Engine UI icon SVG; no Editor assets are required to regenerate it."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import uuid
import xml.etree.ElementTree as ET
from PIL import Image


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--work', type=Path, required=True)
    parser.add_argument('--browser', type=Path, required=True)
    args = parser.parse_args()
    args.work.mkdir(parents=True, exist_ok=False)
    output = Path(__file__).resolve().parents[1] / 'Engine/Res/Icons'
    source = output / 'UIControls.svg'
    svg = source.read_text(encoding='utf-8')
    html = args.work / 'atlas.html'
    html.write_text('<html><body style="margin:0;background:transparent">' + svg + '</body></html>', encoding='utf-8')
    raster = args.work / 'atlas.png'
    command = [str(args.browser), '--headless=new', '--disable-gpu', '--hide-scrollbars', '--no-first-run',
               '--no-default-browser-check', '--disable-background-networking', '--disable-component-update', '--disable-sync',
               '--force-device-scale-factor=1', '--default-background-color=00000000',
               '--user-data-dir=' + str(args.work / 'browser-profile'), '--window-size=512,256',
               '--screenshot=' + str(raster), html.resolve().as_uri()]
    process = subprocess.run(command, capture_output=True, timeout=90)
    (args.work / 'rasterizer.log').write_bytes(process.stdout + process.stderr)
    process.check_returncode()
    names = 'ChevronDown ChevronUp ChevronLeft ChevronRight Plus Close First Last Error Separator'.split()
    nodes = list(ET.fromstring(svg))
    assert len(nodes) == len(names)
    icons = []
    with Image.open(raster) as image:
        image = image.crop((0, 0, 512, 128))
        assert image.mode == 'RGBA' and image.getpixel((0, 0))[3] == 0
        for index, (name, node) in enumerate(zip(names, nodes)):
            x, y = index % 8 * 64 + 8, index // 8 * 64 + 8
            assert image.getchannel('A').crop((x, y, x + 48, y + 48)).getbbox(), name
            icons.append(dict(name=name, index=index, rect=[x, y, 48, 48],
                              geometry_sha256=hashlib.sha256(ET.tostring(node)).hexdigest()))
        image.save(output / 'UIControls.png')
    manifest = dict(source='Engine/Res/Icons/UIControls.svg', source_sha256=hashlib.sha256(svg.encode()).hexdigest(),
                    width=512, height=128, cell_size=64, glyph_size=48, padding=8, icons=icons)
    (output / 'UIControls.json').write_text(json.dumps(manifest, indent=2), encoding='utf-8')
    asset = dict(_header=dict(_format_version=1, _guid=str(uuid.uuid5(uuid.NAMESPACE_URL, 'ailuengine://engine/icons/ui-controls')),
                              _asset_type='Ailu::Render::Texture2D', _asset_name='UIControls'), _file='UIControls.png',
                 _import_setting=dict(_content='kColor', _is_srgb=True, _generate_mipmap=False, _is_readable=False,
                                      _max_size='k2048x2048', _compression='kNone', _compression_quality='kFast'))
    (output / 'UIControls.alasset').write_text(json.dumps(asset, indent=4), encoding='utf-8')
    print(json.dumps(dict(icons=len(icons), size=[512, 128], transparent=True)))


if __name__ == '__main__':
    Main()
