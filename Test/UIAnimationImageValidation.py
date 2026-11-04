"""Measure the Rotate demo's solid button area before/after a 25 degree rotation.

Usage: python Test/UIAnimationImageValidation.py OUTPUT [--stdout-only]
Requires Pillow. The optional read-only mode prints the report without writing it.
This pixel regression does not replace visual review or native input acceptance.
"""

import argparse
from collections import Counter
import json
import math
from pathlib import Path
import sys

from PIL import Image


kColorDistance = 6
kBackgroundSeparation = 40
kMinimumRatio = 0.85
kMaximumRatio = 1.15
kRotationRadians = math.radians(25)
kRoiPadding = 2
kTargetName = "UIAnimationDemoRotate"


def LoadJson(file_path):
    return json.loads(file_path.read_text(encoding="utf-8-sig"))


def DemoWidget(chrome):
    matches = [widget for widget in chrome["widgets"] if widget["name"] == "UIAnimationDemo"]
    if len(matches) != 1:
        raise ValueError("Expected exactly one UIAnimationDemo Widget")
    return matches[0]


def RotateTarget(widget):
    matches = [element for element in widget["elements"] if element["name"] == kTargetName]
    if len(matches) != 1:
        raise ValueError("Expected exactly one Rotate target")
    rect = matches[0]["rect"]
    if len(rect) != 4 or not all(math.isfinite(value) for value in rect) or rect[2] <= 0 or rect[3] <= 0:
        raise ValueError("Rotate target has invalid bounds")
    return rect


def DistanceSquared(first, second):
    return sum((a - b) ** 2 for a, b in zip(first, second))


def Bounds(points, padding):
    return [math.floor(min(point[0] for point in points)) - padding,
            math.floor(min(point[1] for point in points)) - padding,
            math.ceil(max(point[0] for point in points)) + padding,
            math.ceil(max(point[1] for point in points)) + padding]


def ValidateRoi(roi, image, widget):
    left, top, right, bottom = roi
    if left < 0 or top < 0 or right > image.width or bottom > image.height or left >= right or top >= bottom:
        raise ValueError(f"ROI {roi} exceeds capture dimensions {image.size}")
    for element in widget["elements"]:
        # editor.chrome attaches style_id to native Buttons, including the demo's action controls.
        if element["name"] == kTargetName or "style_id" not in element:
            continue
        x, y, width, height = element["rect"]
        if left < x + width and right > x and top < y + height and bottom > y:
            raise ValueError(f"Rotate ROI overlaps another primary button: {element['name']}")


def LargestColorComponent(image, roi, primary_rgb):
    cropped = image.crop(roi)
    width, height = cropped.size
    pixels = [cropped.getpixel((x, y)) for y in range(height) for x in range(width)]
    matching = {index for index, color in enumerate(pixels) if DistanceSquared(color, primary_rgb) <= kColorDistance ** 2}
    total = len(matching)
    largest = 0
    components = 0
    while matching:
        seed = matching.pop()
        pending = [seed]
        area = 0
        components += 1
        while pending:
            index = pending.pop()
            area += 1
            x, y = index % width, index // width
            neighbors = []
            if x > 0:
                neighbors.append(index - 1)
            if x + 1 < width:
                neighbors.append(index + 1)
            if y > 0:
                neighbors.append(index - width)
            if y + 1 < height:
                neighbors.append(index + width)
            for neighbor in neighbors:
                if neighbor in matching:
                    matching.remove(neighbor)
                    pending.append(neighbor)
        largest = max(largest, area)
    return {"largest_connected_pixels": largest, "matching_pixels": total, "component_count": components}


def CapturePath(capture, directory):
    files = [Path(file) for file in capture["files"] if str(file).lower().endswith(".png")]
    if capture.get("state") != "completed" or capture.get("completed_frames") != 1 or len(files) != 1:
        raise ValueError("Expected one completed PNG capture")
    return files[0] if files[0].is_absolute() else directory / files[0]


def AnalyzeTheme(directory, theme_result):
    theme = theme_result["theme"]
    neutral_widget = DemoWidget(LoadJson(directory / "raw" / f"{theme}_neutral_chrome.json"))
    forward_widget = DemoWidget(LoadJson(directory / "raw" / f"{theme}_forward_chrome.json"))
    x, y, width, height = RotateTarget(neutral_widget)
    corners = [(0, 0), (width, 0), (0, height), (width, height)]
    # UI ToMatrix + TransformCoord: [local_x, local_y] * [[cos, -sin], [sin, cos]], then translate to the neutral origin.
    cosine, sine = math.cos(kRotationRadians), math.sin(kRotationRadians)
    rotated_corners = [(x + local_x * cosine + local_y * sine, y - local_x * sine + local_y * cosine)
                       for local_x, local_y in corners]
    neutral_roi = Bounds([(x, y), (x + width, y + height)], kRoiPadding)
    forward_roi = Bounds(rotated_corners, kRoiPadding)
    neutral_path = CapturePath(theme_result["neutral_capture"], directory)
    forward_path = CapturePath(theme_result["forward_capture"], directory)
    with Image.open(neutral_path) as source:
        neutral_image = source.convert("RGB")
    with Image.open(forward_path) as source:
        forward_image = source.convert("RGB")
    ValidateRoi(neutral_roi, neutral_image, neutral_widget)
    ValidateRoi(forward_roi, forward_image, forward_widget)
    center_roi = [math.ceil(x + width * 0.15), math.ceil(y + height * 0.15),
                  math.floor(x + width * 0.85), math.floor(y + height * 0.85)]
    center_histogram = Counter(neutral_image.getpixel((column, row))
                               for row in range(center_roi[1], center_roi[3]) for column in range(center_roi[0], center_roi[2]))
    primary_rgb, mode_pixels = center_histogram.most_common(1)[0]
    # Background comes from an independent exterior ring; text and antialiased rounded corners are excluded from its mode.
    ring_roi = Bounds([(x, y), (x + width, y + height)], 6)
    ValidateRoi(ring_roi, neutral_image, neutral_widget)
    background_pixels = [neutral_image.getpixel((column, row))
                         for row in range(ring_roi[1], ring_roi[3])
                         for column in range(ring_roi[0], ring_roi[2])
                         if column < x or column >= x + width or row < y or row >= y + height]
    background_rgb, _ = Counter(background_pixels).most_common(1)[0]
    separation = math.sqrt(DistanceSquared(primary_rgb, background_rgb))
    neutral_count = LargestColorComponent(neutral_image, neutral_roi, primary_rgb)
    forward_count = LargestColorComponent(forward_image, forward_roi, primary_rgb)
    denominator = neutral_count["largest_connected_pixels"]
    ratio = forward_count["largest_connected_pixels"] / denominator if denominator else None
    checks = {
        "matching_capture_dimensions": neutral_image.size == forward_image.size,
        "primary_separated_from_background": separation > kBackgroundSeparation,
        "neutral_has_substantial_solid_body": denominator > width * height * 0.25,
        "rotation_preserves_solid_area": ratio is not None and kMinimumRatio <= ratio <= kMaximumRatio,
    }
    return {"theme": theme, "status": "PASS" if all(checks.values()) else "FAIL", "checks": checks,
            "dimensions": {"neutral": list(neutral_image.size), "forward": list(forward_image.size)},
            "images": {"neutral": str(neutral_path), "forward": str(forward_path)},
            "neutral_rect": [x, y, width, height], "rotated_corners": rotated_corners,
            "rois": {"neutral": neutral_roi, "forward": forward_roi, "primary_mode_center": center_roi, "background_ring": ring_roi},
            "primary_rgb": list(primary_rgb), "primary_mode_pixels": mode_pixels, "background_rgb": list(background_rgb),
            "primary_background_distance": separation, "counts": {"neutral": neutral_count, "forward": forward_count}, "area_ratio": ratio}


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="Existing UIAnimationValidation output directory")
    parser.add_argument("--stdout-only", action="store_true", help="Analyze read-only without writing image-analysis.json")
    arguments = parser.parse_args()
    directory = arguments.directory.resolve()
    report = {"status": "FAIL", "directory": str(directory), "themes": [], "errors": [],
              "thresholds": {"rgb_euclidean_distance": kColorDistance, "minimum_background_separation": kBackgroundSeparation,
                             "minimum_area_ratio": kMinimumRatio, "maximum_area_ratio": kMaximumRatio},
              "limitations": ["Counts only the largest 4-connected near-primary RGB region; rounded edges, text and AA coverage are excluded.",
                              "Uses PNG output-space RGB thresholds shared by both themes; does not measure linear radiance.",
                              "Checks isolated Rotate button solid area; it does not replace full-image or native input acceptance."]}
    try:
        capture_result = LoadJson(directory / "result.json")
        for theme in ("Light", "Dark"):
            try:
                matches = [entry for entry in capture_result["themes"] if entry["theme"] == theme]
                if len(matches) != 1:
                    raise ValueError(f"Missing or duplicate theme capture: {theme}")
                report["themes"].append(AnalyzeTheme(directory, matches[0]))
            except Exception as error:
                report["errors"].append(f"{theme}: {error}")
    except Exception as error:
        report["errors"].append(str(error))
    if len(report["themes"]) == 2 and not report["errors"] and all(theme["status"] == "PASS" for theme in report["themes"]):
        report["status"] = "PASS"
    serialized = json.dumps(report, indent=2, allow_nan=False)
    if not arguments.stdout_only:
        (directory / "image-analysis.json").write_text(serialized + "\n", encoding="utf-8")
    print(serialized)
    print(f"{report['status']}: UI animation Rotate pixel area")
    return 0 if report["status"] == "PASS" else 1


if __name__ == "__main__":
    sys.exit(Main())
