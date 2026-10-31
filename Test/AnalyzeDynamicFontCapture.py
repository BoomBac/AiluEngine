"""Compare M3 dynamic hinted and MSDF captures from EditorDynamicFontAcceptance."""
import argparse
import json
import warnings
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw

warnings.filterwarnings('ignore', category=DeprecationWarning)

# EditorDynamicFontAcceptance fixture: popup origin (48, 100), text rows start at 52 with 30px pitch.
ROWS = {
    'body_10_5': (64, 144, 340, 172),
    'body_12': (64, 174, 340, 202),
    'body_14': (64, 204, 340, 234),
    'emphasis_10_5': (64, 234, 340, 262),
    'monospace_10_5': (64, 324, 340, 352),
}
INPUT = (64, 518, 360, 546)


def Lum(pixel):
    return (pixel[0] * 299 + pixel[1] * 587 + pixel[2] * 114) / 1000.0


def AnalyzeRegion(image, box):
    crop = image.crop(box).convert('RGB')
    pixels = list(crop.getdata())
    lums = [Lum(pixel) for pixel in pixels]
    ordered = sorted(lums)
    background = ordered[int(len(ordered) * 0.95)]
    ink_threshold = background - 40.0
    solid_threshold = background - 90.0
    ink = [value for value in lums if value < ink_threshold]
    solid = [value for value in lums if value < solid_threshold]
    mid = [value for value in lums if ink_threshold <= value < background - 5.0]
    return dict(background=background, ink_pixels=len(ink), solid_pixels=len(solid), mid_pixels=len(mid),
                mean_ink=sum(ink) / len(ink) if ink else None,
                min_lum=min(lums), size=list(crop.size)), crop


def Nearest(image, factor):
    return image.resize((image.width * factor, image.height * factor), Image.Resampling.NEAREST)


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--run', type=Path, required=True)
    args = parser.parse_args()
    result = json.loads((args.run / 'result.json').read_text())

    def Load(name):
        return Image.open(Path(result['captures'][name])).convert('RGB')

    msdf = Load('msdf_10_5')
    hinted = Load('hinted_10_5')
    initial = Load('b1_light_dynamic')
    roundtrip = Load('b1_light_roundtrip')
    restored = Load('hidden_restored')

    report = dict(regions={}, image_diffs={})
    tiles = []
    for name, box in {**ROWS, 'input': INPUT}.items():
        msdf_metrics, msdf_crop = AnalyzeRegion(msdf, box)
        hinted_metrics, hinted_crop = AnalyzeRegion(hinted, box)
        report['regions'][name] = dict(msdf=msdf_metrics, hinted=hinted_metrics)
        if name == 'body_10_5':
            for label, crop in [('MSDF', msdf_crop), ('AutoLight', hinted_crop)]:
                tiles.append((label, Nearest(crop, 8)))
    for name, image in [('roundtrip', roundtrip), ('hidden_restored', restored)]:
        difference = Image.new('L', initial.size)
        difference.putdata([abs(a - b) for a, b in zip(initial.convert('L').getdata(), image.convert('L').getdata())])
        changed = sum(1 for value in difference.getdata() if value > 8)
        entry = dict(changed_pixels=changed, total_pixels=initial.width * initial.height,
                     changed_fraction=changed / float(initial.width * initial.height), regions={})
        for label, box in [('fixture', (48, 100, 928, 570)), ('text', (64, 144, 340, 234)),
                           ('input', (64, 518, 464, 546))]:
            region = ImageChops.difference(initial.crop(box), image.crop(box)).convert('L')
            region_changed = sum(value > 8 for value in region.getdata())
            entry['regions'][label] = dict(changed_pixels=region_changed, total_pixels=region.width * region.height)
        report['image_diffs'][name] = entry

    width = sum(tile.width for _, tile in tiles) + 24 * (len(tiles) - 1)
    height = max(tile.height for _, tile in tiles) + 30
    sheet = Image.new('RGB', (width, height), (245, 245, 245))
    draw = ImageDraw.Draw(sheet)
    x = 0
    for label, tile in tiles:
        draw.text((x, 6), label, fill=(20, 20, 20))
        sheet.paste(tile, (x, 24))
        x += tile.width + 24
    sheet.save(args.run / 'font-compare-8x.png')

    # Keep the full 1x fixture row for orientation.
    msdf.crop(ROWS['body_10_5']).save(args.run / 'msdf-body-10_5-1x.png')
    hinted.crop(ROWS['body_10_5']).save(args.run / 'hinted-body-10_5-1x.png')
    (args.run / 'font-analysis.json').write_text(json.dumps(report, indent=2))
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    Main()
