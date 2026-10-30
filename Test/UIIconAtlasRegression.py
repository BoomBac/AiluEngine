"""Check enum/atlas alignment, transparent cell gutters and runtime import settings."""
import hashlib
import json
from pathlib import Path
import re
from PIL import Image


def Main():
    root = Path(__file__).resolve().parents[1]
    directory = root / 'Engine/Res/Icons'
    manifest = json.loads((directory / 'UIControls.json').read_text())
    header = (root / 'Engine/Inc/UI/Icon.h').read_text()
    enum = re.search(r'enum class EUIIcon : u32\s*\{([^}]+)', header)[1]
    names = [name.strip() for name in enum.split(',') if name.strip() != 'None']
    assert names == [icon['name'] for icon in manifest['icons']]
    assert hashlib.sha256((directory / 'UIControls.svg').read_bytes()).hexdigest() == manifest['source_sha256']
    with Image.open(directory / 'UIControls.png') as image:
        assert image.mode == 'RGBA' and image.size == (512, 128)
        alpha = image.getchannel('A')
        for index, icon in enumerate(manifest['icons']):
            assert icon['index'] == index
            x, y, width, height = icon['rect']
            assert (x, y, width, height) == (index % 8 * 64 + 8, index // 8 * 64 + 8, 48, 48)
            assert alpha.crop((x, y, x + width, y + height)).getbbox(), icon['name']
            cell = alpha.crop((x - 8, y - 8, x + 56, y + 56))
            assert all(cell.crop(rect).getbbox() is None for rect in
                       [(0, 0, 64, 8), (0, 56, 64, 64), (0, 0, 8, 64), (56, 0, 64, 64)]), icon['name']
    setting = json.loads((directory / 'UIControls.alasset').read_text())['_import_setting']
    assert not setting['_generate_mipmap'] and setting['_compression'] == 'kNone'
    assert 'editor://' not in header + (root / 'Engine/Src/UI/Icon.cpp').read_text()
    print('PASS: enum order, SVG hash, 10 glyphs, cell gutters, import settings, Engine resource boundary')


if __name__ == '__main__':
    Main()
