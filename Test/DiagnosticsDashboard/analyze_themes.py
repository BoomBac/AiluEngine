"""对已捕获的双主题PNG做离线尺寸/主题像素核验；不启动浏览器。"""
import argparse
import json
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "Tools/DiagnosticsDashboard"))
from images import InspectImage

parser = argparse.ArgumentParser()
parser.add_argument("--directory", required=True)
options = parser.parse_args()
root = Path(options.directory)
results = []
for theme, expected in (("light", dict(r=233, g=231, b=225)), ("dark", dict(r=11, g=12, b=15))):
    image = InspectImage(root / (theme + ".png"), pixel=(0, 0))
    observed = image["selected_pixel"]["values"]
    if image["width"] != 1440 or image["height"] != 1000 or any(observed[key] != value for key, value in expected.items()):
        raise ValueError("Theme screenshot size/background mismatch: " + theme)
    results.append(dict(theme=theme, source=image["source"], width=image["width"], height=image["height"], background=observed))
with (root / "pixel-validation.json").open("x", encoding="utf-8") as stream:
    json.dump(dict(status="PASS", level="Screenshot dimensions and exact CSS background pixels; visual review separate", results=results), stream, indent=2)
print("PASS 2 themes; 1440x1000; exact light/dark CSS backgrounds")
