"""Validate real DXR/Compute/DXR captures; report sanity and continuity separately from visual acceptance."""
import hashlib
import json
import math
import re
import struct
import sys
from pathlib import Path


def ReadJson(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def Analyze(directory):
    failures, rows, gaps = [], [], {}
    runtime = ReadJson(directory / "run-summary.json")
    if runtime["NodeExit"] != 0 or runtime["EditorExit"] != 0 or runtime["ForcedStop"] or not runtime["RenderThread"]:
        failures.append("Capture, graceful shutdown or actual render worker failed")
    integrity = ReadJson(directory / "workspace-integrity.json")
    if not all(row["Restored"] for row in integrity):
        failures.append("Workspace/runtime restoration failed")
    if len(ReadJson(directory / "meshes.json")["items"]) != 9:
        failures.append("Missing independent nine-mesh scene input")
    original = ReadJson(directory / "original_settings.json")
    if original != ReadJson(directory / "restored_settings.json"):
        failures.append("Render settings were not restored")
    camera, restored = (ReadJson(directory / name) for name in ("original_camera.json", "restored_camera.json"))
    for key in ("target_position", "pitch_degrees", "yaw_degrees", "fov_degrees", "aa_mode", "projection_type", "orthographic_size"):
        if key in camera and camera[key] != restored.get(key):
            failures.append("Camera changed: " + key)
    for name, hardware in (("dxr_initial", True), ("compute", False), ("dxr_return", True)):
        settings = ReadJson(directory / (name + "_settings.json"))
        state = ReadJson(directory / (name + "_state.json"))
        if not (settings["enabled"] and settings["hardware_supported"] and settings["hardware_ray_tracing"] == hardware
                and settings["accumulation_mode"] == "reference" and state["entity_count"] >= 9 and state["tlas_node_count"] > 0):
            failures.append(name + ": wrong path or empty scene")
        status = ReadJson(directory / (name + "_native_status.json"))
        expected_pass = "RayTrace GI DXR" if hardware else "RayTrace GI"
        if (status.get("pass_name") != expected_pass or status.get("resource_name") != "RayTraceGI_PathTraceRaw"
                or status["state"] != "completed" or status["completed_frames"] != 4):
            failures.append(name + ": wrong native pass capture")
        paths = list((directory / (name + "_native")).glob("session_*/capture.json"))
        if len(paths) != 1:
            failures.append(name + ": missing native capture manifest")
            continue
        manifest = ReadJson(paths[0])
        frames = sorted(manifest["frames"], key=lambda frame: frame["capture_index"])
        if not (manifest["state"] == "completed" and manifest["format"] == 2 and len(frames) == 4
                and manifest["mip_count"] == manifest["array_size"] == 1):
            failures.append(name + ": native shape/format/count mismatch")
            continue
        width, height = manifest["width"], manifest["height"]
        engine_frames = [frame["engine_frame"] for frame in frames]
        gaps[name] = [b - a for a, b in zip(engine_frames, engine_frames[1:])]
        if [frame["capture_index"] for frame in frames] != list(range(4)) or any(b <= a for a, b in zip(engine_frames, engine_frames[1:])):
            failures.append(name + ": duplicate/reordered frames")
        for frame in frames:
            data = (paths[0].parent / frame["file"]).read_bytes()
            fourcc = data[84:88]
            offset = 148 if fourcc == b"DX10" else 128
            valid_format = fourcc == struct.pack("<I", 116) or (fourcc == b"DX10" and struct.unpack_from("<I", data, 128)[0] == 2)
            if not (data[:4] == b"DDS " and valid_format and len(data) == offset + width * height * 16
                    and struct.unpack_from("<2I", data, 12) == (height, width)):
                failures.append(name + ": DDS native layout mismatch")
                continue
            total, squared, minimum, maximum, nonzero, finite = 0.0, 0.0, math.inf, -math.inf, 0, True
            for pixel in struct.iter_unpack("<4f", data[offset:]):
                finite &= all(math.isfinite(value) for value in pixel)
                rgb = pixel[:3]
                total += sum(rgb)
                squared += sum(value * value for value in rgb)
                minimum, maximum = min(minimum, *rgb), max(maximum, *rgb)
                nonzero += any(value != 0.0 for value in rgb)
            mean = total / (width * height * 3)
            if not finite or maximum <= 0.0 or nonzero == 0 or minimum == maximum:
                failures.append(name + ": nonfinite/blank/uniform native output")
            rows.append(dict(mode=name, capture_index=frame["capture_index"], engine_frame=frame["engine_frame"], width=width, height=height,
                             rgb_mean=mean, rgb_min=minimum, rgb_max=maximum, rgb_variance=squared / (width * height * 3) - mean * mean,
                             nonzero_pixels=nonzero, finite=finite, sha256=hashlib.sha256(data[offset:]).hexdigest()))
        for suffix, pass_name in (("debug", "Debug GI"), ("present", "FinalBlit")):
            paths_png = list((directory / (name + "_" + suffix)).glob("session_*/capture.json"))
            png_status = ReadJson(directory / (name + "_" + suffix + "_status.json"))
            if len(paths_png) != 1 or png_status["state"] != "completed" or png_status["pass_name"] != pass_name:
                failures.append(name + ": missing/wrong display pass capture")
                continue
            present = ReadJson(paths_png[0])
            if present["state"] != "completed" or len(present["frames"]) != 1:
                failures.append(name + ": display pass count mismatch")
                continue
            png = (paths_png[0].parent / present["frames"][0]["file"]).read_bytes()
            if png[:8] != b"\x89PNG\r\n\x1a\n" or not all(struct.unpack_from(">2I", png, 16)):
                failures.append(name + ": invalid display PNG")
    log = (directory / "FileAppender_log.txt").read_text(encoding="utf-8-sig", errors="replace")
    if re.search(r"D3D12 debug layer immediate: severity=[01]|ASSERT FAILED|device removal detected", log, re.IGNORECASE):
        failures.append("Native validation/assertion/device error")
    result = dict(status="FAIL" if failures else "PASS", failures=failures, native_frames=len(rows), frames=rows, engine_frame_steps=gaps,
                  scope="Exact DXR/Compute pass selector, finite/nonblank linear pixels, real RenderThread and restored settings; Monte Carlo images are not bitwise goldens",
                  visual_acceptance="Separate manual review required; positive engine-frame gaps are reported, not assumed contiguous")
    (directory / "numeric_analysis.json").write_text(json.dumps(result, indent=2))
    print(json.dumps(dict(status=result["status"], failures=failures, native_frames=len(rows))))
    return bool(failures)


if __name__ == "__main__":
    raise SystemExit(Analyze(Path(sys.argv[1])))
