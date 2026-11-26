import argparse
import json
import math
import struct
from pathlib import Path


K_ABSOLUTE_TOLERANCE = 2.0e-5
K_RELATIVE_TOLERANCE = 2.0e-4


def ReadDds(path):
    data = path.read_bytes()
    if data[:4] != b"DDS ":
        raise ValueError(f"Not a DDS file: {path}")
    height, width = struct.unpack_from("<II", data, 12)
    if data[84:88] == b"DX10":
        format_id = struct.unpack_from("<I", data, 128)[0]
        offset = 148
    else:
        format_id = struct.unpack_from("<I", data, 84)[0]
        offset = 128
    if format_id not in (2, 10, 113, 116):
        raise ValueError(f"Unsupported native DDS format {format_id}: {path}")
    fmt = "<f" if format_id in (2, 116) else "<e"
    expected_size = width * height * 4 * struct.calcsize(fmt)
    payload = data[offset:offset + expected_size]
    if len(payload) != expected_size:
        raise ValueError(f"DDS payload size mismatch: {path}")
    values = [item[0] for item in struct.iter_unpack(fmt, payload)]
    return width, height, values


def ManifestFiles(directory):
    manifest_path = directory / "capture.json"
    if not manifest_path.is_file():
        candidates = sorted(directory.glob("session_*/capture.json"))
        if len(candidates) != 1:
            raise ValueError(f"Expected one ImageCaptureService session under {directory}, found {len(candidates)}")
        manifest_path = candidates[0]
        directory = manifest_path.parent
    manifest = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
    if manifest.get("state") != "completed" or manifest.get("output_format") != "dds_native":
        raise ValueError(f"Capture is not a completed native DDS sequence: {manifest_path}")
    frames = sorted(manifest.get("frames", []), key=lambda frame: frame["capture_index"])
    if len(frames) != manifest.get("frame_count"):
        raise ValueError(f"Capture frame count mismatch: {manifest_path}")
    files = []
    for index, frame in enumerate(frames):
        if frame["capture_index"] != index:
            raise ValueError(f"Capture indices are not contiguous: {manifest_path}")
        path = Path(frame["file"])
        if not path.is_absolute():
            path = directory / path
        files.append((path, int(frame["engine_frame"])))
    return manifest, files


def ReadRun(directory):
    report = json.loads((directory / "production-run.json").read_text(encoding="utf-8-sig"))
    samples = [json.loads(line) for line in (directory / "sample-range.jsonl").read_text(encoding="utf-8-sig").splitlines()
               if line.strip()]
    count = int(report["sample_count"])
    if len(samples) != count:
        raise ValueError(f"Expected {count} path sample records under {directory}")
    for index, sample in enumerate(samples):
        if sample["sample_index"] != index or sample["sample_seed"] != index:
            raise ValueError(f"Path sample/seed range is not exactly 0..{count - 1} under {directory}")
        if index and sample["engine_frame"] != samples[index - 1]["engine_frame"] + 1:
            raise ValueError(f"Captured path frames are not contiguous under {directory}")
    return report, samples


def ReadSequence(directory):
    manifest, files = ManifestFiles(directory)
    images = []
    for path, frame in files:
        if not path.is_file():
            raise ValueError(f"Captured image is missing: {path}")
        width, height, values = ReadDds(path)
        if manifest.get("width") != width or manifest.get("height") != height:
            raise ValueError(f"DDS dimensions do not match capture manifest: {path}")
        images.append((frame, width, height, values))
    return manifest, images


def CompareImages(before, after, channel_count=3):
    if len(before) != len(after):
        raise ValueError("Before/after sequence lengths differ")
    samples = []
    all_errors = []
    all_ratios = []
    all_reference_values = []
    max_ratio = 0.0
    exceeded = 0
    scalar_count = 0
    nonfinite_before = 0
    nonfinite_after = 0
    nonblack_samples = 0
    for index, (left, right) in enumerate(zip(before, after)):
        if left[1:3] != right[1:3]:
            raise ValueError(f"Before/after dimensions differ in frame {index}")
        left_values, right_values = left[3], right[3]
        if len(left_values) != len(right_values):
            raise ValueError(f"Before/after scalar counts differ in frame {index}")
        frame_errors = []
        for pixel_index in range(len(left_values) // 4):
            for channel_index in range(channel_count):
                value_index = pixel_index * 4 + channel_index
                reference = left_values[value_index]
                value = right_values[value_index]
                if not math.isfinite(reference):
                    nonfinite_before += 1
                if not math.isfinite(value):
                    nonfinite_after += 1
                if math.isfinite(reference) and abs(reference) > 1.0e-7:
                    nonblack_samples += 1
                if math.isfinite(reference) and math.isfinite(value):
                    error = abs(value - reference)
                    tolerance = K_ABSOLUTE_TOLERANCE + K_RELATIVE_TOLERANCE * abs(reference)
                    ratio = error / tolerance
                    normalized_ratio = error / (0.01 + abs(reference))
                    max_ratio = max(max_ratio, ratio)
                    exceeded += error > tolerance
                    frame_errors.append(error)
                    all_errors.append(error)
                    all_ratios.append(normalized_ratio)
                    all_reference_values.append(reference)
                scalar_count += 1
        samples.append({
            "sample_index": index,
            "engine_frame_before": left[0],
            "engine_frame_after": right[0],
            "max_abs_error": max(frame_errors, default=0.0),
            "mean_abs_error": sum(frame_errors) / max(1, len(frame_errors)),
        })
    sorted_errors = sorted(all_errors)
    p99_index = min(len(sorted_errors) - 1, int(0.99 * len(sorted_errors))) if sorted_errors else 0
    sorted_ratios = sorted(all_ratios)
    p99_ratio_index = min(len(sorted_ratios) - 1, int(0.99 * len(sorted_ratios))) if sorted_ratios else 0
    reference_rms = math.sqrt(sum(value * value for value in all_reference_values) /
                              max(1, len(all_reference_values)))
    rmse = math.sqrt(sum(error * error for error in all_errors) / max(1, len(all_errors)))
    nrmse = rmse / max(reference_rms, 0.01)
    p99_normalized_error = sorted_ratios[p99_ratio_index] if sorted_ratios else 0.0
    report = {
        "sample_count": len(samples),
        "width": before[0][1] if before else 0,
        "height": before[0][2] if before else 0,
        "scalar_count": scalar_count,
        "nonfinite_before": nonfinite_before,
        "nonfinite_after": nonfinite_after,
        "nonblack_rgb_samples": nonblack_samples,
        "reference_rms": reference_rms,
        "max_abs_error": max(all_errors, default=0.0),
        "mean_abs_error": sum(all_errors) / max(1, len(all_errors)),
        "rmse": rmse,
        "nrmse": nrmse,
        "p99_abs_error": sorted_errors[p99_index] if sorted_errors else 0.0,
        "p99_normalized_error": p99_normalized_error,
        "max_tolerance_ratio": max_ratio,
        "threshold_exceeded_scalars": exceeded,
        "passes_fixed_value_threshold": exceeded == 0 and nonfinite_before == 0 and nonfinite_after == 0,
        "passes_m0_hdr_threshold": nrmse <= 0.005 and p99_normalized_error <= 0.02,
        "per_sample": samples,
    }
    if nonblack_samples == 0:
        report["passes_fixed_value_threshold"] = False
        report["passes_m0_hdr_threshold"] = False
    report["passes_threshold"] = report["passes_fixed_value_threshold"] and report["passes_m0_hdr_threshold"]
    return report


def ValidateGuide(path, label):
    manifest, images = ReadSequence(path)
    if len(images) != 1:
        raise ValueError(f"Expected one final guide image under {path}")
    _, width, height, values = images[0]
    if any(not math.isfinite(value) for value in values):
        raise ValueError(f"{label} guide contains non-finite values under {path}")
    pixels = [values[index:index + 4] for index in range(0, len(values), 4)]
    if any(pixel[3] < -1.0e-4 or pixel[3] > 1.0001 for pixel in pixels):
        raise ValueError(f"{label} guide coverage lies outside [0,1] under {path}")
    covered = [pixel for pixel in pixels if pixel[3] > 0.0]
    if not covered:
        raise ValueError(f"{label} guide has no first-hit coverage under {path}")
    if label == "normal":
        nonzero_normal_count = 0
        for pixel in covered:
            length = math.sqrt(sum(component * component for component in pixel[:3]))
            if length > pixel[3] + 1.0e-4:
                raise ValueError(f"{label} signed normal mean exceeds its surface coverage under {path}")
            nonzero_normal_count += length > 1.0e-4
        if nonzero_normal_count == 0:
            raise ValueError(f"{label} guide has no nonzero signed normal means under {path}")
    else:
        if not any(any(abs(channel) > 1.0e-7 for channel in pixel[:3]) for pixel in covered):
            raise ValueError(f"{label} guide has zero albedo under {path}")
    return {"width": width, "height": height, "covered_pixels": len(covered), "frame": images[0][0]}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--baseline", required=True, type=Path)
    parser.add_argument("--current", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()

    baseline_report, baseline_samples = ReadRun(args.baseline)
    current_report, current_samples = ReadRun(args.current)
    for key in ("backend", "hardware_ray_tracing", "variant", "sample_count", "guides", "scene"):
        if baseline_report[key] != current_report[key]:
            raise ValueError(f"Before/after runtime setting differs: {key}")
    baseline_manifest, baseline_raw = ReadSequence(args.baseline / "raw")
    current_manifest, current_raw = ReadSequence(args.current / "raw")
    for manifest, images, samples, label in (
        (baseline_manifest, baseline_raw, baseline_samples, "baseline"),
        (current_manifest, current_raw, current_samples, "current"),
    ):
        if len(images) != len(samples) or any(image[0] != sample["engine_frame"]
                                              for image, sample in zip(images, samples)):
            raise ValueError(f"{label} raw DDS manifest frames do not match the seeded dispatch report")
    if baseline_manifest["width"] != current_manifest["width"] or baseline_manifest["height"] != current_manifest["height"]:
        raise ValueError("Before/after raw capture dimensions differ")
    raw_result = CompareImages(baseline_raw, current_raw)
    guide_result = None
    if baseline_report["guides"]:
        guide_albedo_before = ValidateGuide(args.baseline / "guides_albedo", "albedo")
        guide_albedo_after = ValidateGuide(args.current / "guides_albedo", "albedo")
        guide_normal_before = ValidateGuide(args.baseline / "guides_normal", "normal")
        guide_normal_after = ValidateGuide(args.current / "guides_normal", "normal")
        if (guide_albedo_before["frame"] != baseline_samples[-1]["engine_frame"] or
                guide_normal_before["frame"] != baseline_samples[-1]["engine_frame"] or
                guide_albedo_after["frame"] != current_samples[-1]["engine_frame"] or
                guide_normal_after["frame"] != current_samples[-1]["engine_frame"]):
            raise ValueError("final guide DDS images do not match the final raw sample frame")
        albedo_before = ReadSequence(args.baseline / "guides_albedo")[1]
        albedo_after = ReadSequence(args.current / "guides_albedo")[1]
        normal_before = ReadSequence(args.baseline / "guides_normal")[1]
        normal_after = ReadSequence(args.current / "guides_normal")[1]
        albedo_result = CompareImages(albedo_before, albedo_after, 4)
        normal_result = CompareImages(normal_before, normal_after, 4)
        guide_result = {
            "albedo_before": guide_albedo_before,
            "albedo_after": guide_albedo_after,
            "normal_before": guide_normal_before,
            "normal_after": guide_normal_after,
            "albedo_comparison": albedo_result,
            "normal_comparison": normal_result,
            "passes": albedo_result["passes_threshold"] and normal_result["passes_threshold"],
        }
    result = {
        "validation": f"{baseline_report['backend']} raw HDR and optional OIDN first-hit guide before/after DDS native comparison",
        "threshold": {"absolute": K_ABSOLUTE_TOLERANCE, "relative": K_RELATIVE_TOLERANCE},
        "variant": baseline_report["variant"],
        "sample_count": baseline_report["sample_count"],
        "baseline_samples": baseline_samples,
        "current_samples": current_samples,
        "raw_comparison": raw_result,
        "guides": guide_result,
        "passes": raw_result["passes_threshold"] and (guide_result is None or guide_result["passes"]),
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({"variant": result["variant"], "spp": result["sample_count"],
                      "raw_max_abs_error": raw_result["max_abs_error"],
                      "raw_exceeded": raw_result["threshold_exceeded_scalars"],
                      "guides_pass": None if guide_result is None else guide_result["passes"],
                      "passes": result["passes"]}, indent=2))
    return 0 if result["passes"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
