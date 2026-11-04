"""M2 image oracle: inherited draw alpha and visible intermediate Hover colors.

Usage: python Test/UIAnimationM2ImageValidation.py F:/AiluEngine/TestArtifacts/<run>
Pillow required. Fixed tolerances are defined before capture; keep failed evidence.
"""
import json
from collections import Counter
from pathlib import Path
import sys
from PIL import Image

kAlphaTolerance = 5
kMinimumColorChange = 2


def Load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def Element(chrome, name):
    return next(element for widget in chrome["widgets"] if widget["name"] == "UIVisualAnimationDemo"
                for element in widget["elements"] if element["name"] == name)


def Mode(image, rect, inset=4):
    x, y, width, height = rect
    return Counter(image.getpixel((column, row))
                   for row in range(int(y + inset), int(y + height - inset))
                   for column in range(int(x + inset), int(x + width - inset))).most_common(1)[0][0]


def Linear(value):
    value /= 255
    return value / 12.92 if value <= 0.04045 else ((value + 0.055) / 1.055) ** 2.4


def Srgb(value):
    return round(255 * (12.92 * value if value <= 0.0031308 else 1.055 * value ** (1 / 2.4) - 0.055))


def Main():
    directory = Path(sys.argv[1])
    result = Load(directory / "result.json")
    reports = []
    for theme in result["themes"]:
        name = theme["theme"]
        normal = Load(directory / "raw" / f"{name}_normal_chrome.json")
        images = {}
        for state in ["normal", "middle", "hover", "faded"]:
            files = [Path(path) for path in theme[f"{state}_capture"]["files"] if path.endswith(".png")]
            if len(files) != 1:
                raise ValueError("Expected exactly one PNG per state")
            with Image.open(files[0]) as source:
                images[state] = source.convert("RGB")
        alpha_rect = Element(normal, "UIVisualAnimationAlpha")["rect"]
        reference_rect = Element(normal, "UIVisualAnimationReference")["rect"]
        image = images["normal"]
        alpha_rgb = Mode(image, alpha_rect)
        reference_rgb = Mode(image, reference_rect)
        x, y, width, height = alpha_rect
        background_rgb = Mode(image, [x, y - 12, width, 8], 1)
        expected_rgb = tuple(Srgb(0.25 * Linear(opaque) + 0.75 * Linear(background))
                             for opaque, background in zip(reference_rgb, background_rgb))
        error = max(abs(actual - expected) for actual, expected in zip(alpha_rgb, expected_rgb))
        target_rect = Element(normal, "UIVisualAnimationPlain")["rect"]
        colors = {state: Mode(images[state], target_rect) for state in ["normal", "middle", "hover"]}
        difference = lambda first, second: max(abs(a - b) for a, b in zip(first, second))
        checks = {
            "inherited_alpha_matches_quarter_linear_blend": error <= kAlphaTolerance,
            "hover_changes_pixels": difference(colors["normal"], colors["hover"]) >= kMinimumColorChange,
            "middle_differs_from_normal": difference(colors["normal"], colors["middle"]) >= kMinimumColorChange,
            "middle_differs_from_hover": difference(colors["middle"], colors["hover"]) >= kMinimumColorChange,
        }
        reports.append({"theme": name, "status": "PASS" if all(checks.values()) else "FAIL", "checks": checks,
                        "alpha_rgb": alpha_rgb, "opaque_rgb": reference_rgb, "background_rgb": background_rgb,
                        "expected_alpha_rgb": expected_rgb, "max_alpha_error": error, "hover_rgb": colors})
    report = {"status": "PASS" if len(reports) == 2 and all(item["status"] == "PASS" for item in reports) else "FAIL",
              "tolerances": {"alpha_rgb": kAlphaTolerance, "minimum_color_change": kMinimumColorChange}, "themes": reports}
    (directory / "image-analysis.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2))
    return 0 if report["status"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(Main())
