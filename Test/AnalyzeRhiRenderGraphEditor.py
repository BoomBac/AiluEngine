"""Validate actual M14 raster RG captures, native pixels and runtime restoration; no visual/golden claim."""
import hashlib
import json
import math
import re
import struct
import sys
from pathlib import Path


def ReadJson(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def UnsignedFloat(value, bits):
    exponent, mantissa = value >> bits, value & ((1 << bits) - 1)
    if exponent == 31:
        return math.inf if mantissa == 0 else math.nan
    return math.ldexp(mantissa, -14 - bits) if exponent == 0 else math.ldexp(1 + mantissa / (1 << bits), exponent - 15)


def NativePixels(data, manifest):
    if data[:4] != b"DDS " or len(data) < 128 or struct.unpack_from("<I", data, 4)[0] != 124:
        raise ValueError("Invalid DDS header")
    height, width, _, depth, mips = struct.unpack_from("<5I", data, 12)
    depth, mips = max(1, depth), max(1, mips)
    if (width, height, mips) != (manifest["width"], manifest["height"], manifest["mip_count"]):
        raise ValueError("DDS dimensions/mips disagree with capture manifest")
    fourcc = data[84:88]
    if fourcc == b"DX10":
        if len(data) < 148:
            raise ValueError("Incomplete DX10 header")
        format_id, dimension, _, arrays, _ = struct.unpack_from("<5I", data, 128)
        if arrays != 1 or dimension not in (3, 4) or (dimension == 3 and depth != 1):
            raise ValueError("Unexpected array/resource dimension")
        offset = 148
    else:
        legacy = {113: 10, 116: 2}
        format_id = legacy.get(struct.unpack("<I", fourcc)[0], -1)
        if fourcc == b"\x00\x00\x00\x00":
            masks = struct.unpack_from("<4I", data, 92)
            format_id = 28 if masks[:3] == (255, 65280, 16711680) else 87 if masks[:3] == (16711680, 65280, 255) else -1
        offset = 128
    if format_id != manifest["format"] or manifest["array_size"] != 1:
        raise ValueError(f"Unexpected native format/array: {format_id}/{manifest['format']}")
    formats = {2: ("<4f", 16), 10: ("<4e", 8), 26: ("<I", 4), 28: ("<4B", 4), 87: ("<4B", 4)}
    layout, stride = formats[format_id]
    voxels = sum(max(1, width >> mip) * max(1, height >> mip) * max(1, depth >> mip) for mip in range(mips))
    if len(data) != offset + voxels * stride:
        raise ValueError("Native payload/footprint size mismatch")
    for pixel in struct.iter_unpack(layout, data[offset:]):
        if format_id == 26:
            word = pixel[0]
            yield (UnsignedFloat(word & 2047, 6), UnsignedFloat((word >> 11) & 2047, 6), UnsignedFloat(word >> 22, 5))
        elif format_id in (28, 87):
            yield tuple(value / 255 for value in (pixel if format_id == 28 else (pixel[2], pixel[1], pixel[0], pixel[3])))
        else:
            yield pixel


def Analyze(directory):
    failures, outputs = [], []
    def Check(condition, message):
        if not condition:
            failures.append(message)
    run = ReadJson(directory / "run-summary.json")
    client = ReadJson(directory / "rendergraph-editor-client.json")
    Check(run["NodeExit"] == run["EditorExit"] == 0 and not run["ForcedStop"] and run["RenderThread"], "Runtime/render worker failed")
    Check(client["status"] == "PASS" and not client["restore_errors"] and client["captures"] == 8 and not client["scene_saved"], "Client incomplete")
    Check(run["NoWindowInput"] is False and run["WindowActions"] >= 3 and client["window_actions"] >= 3,
          "Controlled native selection/screenshot input was not exercised")
    Check(all(row["Restored"] for row in ReadJson(directory / "workspace-integrity.json")), "Workspace restoration failed")
    Check(ReadJson(directory / "original_settings.json") == ReadJson(directory / "restored_settings.json"), "Path settings/output size not restored")
    original_camera, restored_camera = (ReadJson(directory / name) for name in ("original_camera.json", "restored_camera.json"))
    for key in ("target_position", "pitch_degrees", "yaw_degrees", "fov_degrees", "aa_mode", "projection_type", "orthographic_size"):
        Check(original_camera.get(key) == restored_camera.get(key), "Camera not restored: " + key)
    original_fog, restored_fog = (ReadJson(directory / name) for name in ("original_fog.json", "restored_fog.json"))
    for key in ("xy_tile_size", "z_slice_count", "temporal", "density", "g", "medium_debug_mode", "jitter", "max_local_lights",
                "bounded_local_lights", "local_lights", "local_light_intensity", "local_light_supersampling", "local_light_shadows"):
        Check(original_fog[key] == restored_fog[key], "Fog not restored: " + key)
    feature_map = lambda name: {row["name"]: row["active"] for row in ReadJson(directory / name)["features"]}
    Check(feature_map("original_features.json") == feature_map("restored_features.json"), "Feature active flags not restored")
    original_volumes, active_volumes, restored_volumes = (ReadJson(directory / name)["items"] for name in
        ("original_volumes.json", "active_volumes.json", "restored_volumes.json"))
    Check(original_volumes == restored_volumes == [] and len(active_volumes) == 1,
          "Temporary global postprocess volume was not added and undone")
    Check(active_volumes[0]["entity_guid"] in {mesh["entity_guid"] for mesh in ReadJson(directory / "meshes.json")["items"]}
          if active_volumes else False, "Postprocess volume target is not a fixture mesh")
    active = feature_map("active_features.json")
    Check(active.get("VolumetricFog"), "Registered Fog not enabled")
    Check(ReadJson(directory / "active_camera.json")["aa_mode"] == 2 and not ReadJson(directory / "active_settings.json")["enabled"],
          "Not raster TAA path")
    active_fog = ReadJson(directory / "active_fog.json")
    Check(abs(active_fog["density"] - .03) < 1e-6 and active_fog["xy_tile_size"] == 16 and active_fog["z_slice_count"] == 32,
          "Fog configuration differs from requested path")
    cloud_registration = ReadJson(directory / "cloud-registration.json")
    Check(cloud_registration["status"] == client["cloud_status"] == "NOT_REGISTERED_IN_DEFAULT_EDITOR" and
          "VolumetricClouds" not in cloud_registration["observed_features"] and "VolumetricClouds" not in active,
          "Default Editor Cloud registration evidence differs from actual callable features")
    original_selection, restored_selection, selected = (ReadJson(directory / name) for name in
        ("original_selection.json", "restored_selection.json", "selected_selection.json"))
    selection_restored = original_selection == restored_selection == []
    native_selection_verified = len(selected) == 1 and selected[0] in {mesh["entity_guid"] for mesh in ReadJson(directory / "meshes.json")["items"]}
    Check(selection_restored, "Original empty selection not restored")
    Check(native_selection_verified, "Native input did not select exactly one baseline mesh")
    for filename, action in (("select-window.json", "select_mesh"), ("restored_selection_window.json", "clear_selection")):
        observation = ReadJson(directory / filename)
        Check(observation["action"] == action and observation["passed"] and observation["after_foreground"] == observation["editor_window"],
              "Native selection action failed: " + action)
    screenshot = ReadJson(directory / "screenshot-window.json")
    screenshot_path = directory / "editor-presented.png"
    native_screenshot_verified = (run["Screenshot"] and screenshot["passed"] and screenshot["before_foreground"] == screenshot["editor_window"] and
        screenshot["after_foreground"] == screenshot["editor_window"] and screenshot_path.is_file() and
        screenshot_path.read_bytes().startswith(b'\x89PNG\r\n\x1a\n'))
    Check(native_screenshot_verified, "Native foreground screenshot failed/incomplete")
    log = (directory / "FileAppender_log.txt").read_text(encoding="utf-8-sig", errors="replace")
    Check(not re.search(r"D3D12 debug layer[^\n]*severity=[01]|ASSERT FAILED|device removal detected", log, re.IGNORECASE), "Native validation failed")
    selectors = [('fog_native', 'VolumetricFog_LightIntegration', 'VolumetricFogAccumTexture'),
                 ('fog_composite', 'VolumetricFog_Composite', '_CameraColorAttachmentA'),
                 ('taa_native', 'TemporalAA', r'_TemporalAA_Target[AB]'), ('bloom_native', 'BloomDownsample_0', 'BloomMip_0'),
                 ('bloom_compose', 'BloomCompose', 'BloomColor'), ('tone_native', 'ToneMapping', 'ToneMappedColor'), ('present_native', 'FinalBlit', '.+'),
                 ('outline_native', 'ApplyOutline', 'ToneMappedColor')]
    for name, pass_name, resource_pattern in selectors:
        try:
            status = ReadJson(directory / (name + '_status.json'))
            Check(status['state'] == 'completed' and status['completed_frames'] == 4 and status['pass_name'] == pass_name, name + ': wrong/incomplete selector')
            targets = re.findall(r'Graph target session=' + str(status['session_id']) + r' pass=(.*?) resource=(.*?) input=(true|false|0|1) index=(\d+)', log)
            Check(len(targets) >= 4 and all(render_pass == pass_name and re.fullmatch(resource_pattern, resource) and is_input in ('false', '0') and index == '0'
                                           for render_pass, resource, is_input, index in targets), name + ': wrong/missing actual native resources')
            manifests = list((directory / name).glob('session_*/capture.json'))
            Check(len(manifests) == 1, name + ': missing/ambiguous manifest')
            manifest = ReadJson(manifests[0])
            frames = sorted(manifest['frames'], key=lambda frame: frame['capture_index'])
            Check(manifest['state'] == 'completed' and manifest['output_format'] == 'dds_native' and len(frames) == 4, name + ': incomplete native capture')
            Check([frame['capture_index'] for frame in frames] == list(range(4)), name + ': bad capture indices')
            engine_frames = [frame['engine_frame'] for frame in frames]
            gaps = [b - a for a, b in zip(engine_frames, engine_frames[1:])]
            Check(gaps == [1, 1, 1], name + ': nonconsecutive engine frames')
            metrics = []
            for frame in frames:
                data = (manifests[0].parent / frame['file']).read_bytes()
                finite, total, count, nonzero, rgb_nonzero, maximum = True, 0., 0, 0, 0, -math.inf
                for pixel in NativePixels(data, manifest):
                    finite &= all(math.isfinite(value) for value in pixel)
                    total += sum(pixel[:3]); count += 1
                    nonzero += any(value != 0 for value in pixel)
                    rgb_nonzero += any(value != 0 for value in pixel[:3])
                    maximum = max(maximum, *pixel)
                Check(finite and nonzero > 0 and maximum > 0, name + ': nonfinite/blank native pixels')
                metrics.append({'engine_frame': frame['engine_frame'], 'voxels': count, 'finite': finite, 'nonzero': nonzero,
                                'rgb_nonzero': rgb_nonzero, 'rgb_mean': total / max(1, count * 3), 'maximum': maximum,
                                'sha256': hashlib.sha256(data).hexdigest()})
            outputs.append({'name': name, 'pass_name': pass_name, 'format': manifest['format'], 'width': manifest['width'],
                            'height': manifest['height'], 'engine_frame_steps': gaps, 'frames': metrics})
        except (OSError, ValueError, KeyError, IndexError, struct.error) as error:
            failures.append(name + ': ' + str(error))
    png_paths = list((directory / 'present_png').glob('session_*/*.png'))
    Check(len(png_paths) == 1 and png_paths[0].read_bytes().startswith(b'\x89PNG\r\n\x1a\n'), 'Presented PNG missing/invalid')
    result = {'status': 'FAIL' if failures else 'PASS', 'failures': failures, 'native_frames': sum(len(row['frames']) for row in outputs),
              'outputs': outputs, 'selection_restored': selection_restored, 'native_selection_verified': native_selection_verified,
              'native_screenshot_verified': native_screenshot_verified,
              'cloud_status': cloud_registration['status'],
              'scope': 'Registered raster RG Fog/TAA/Bloom/ToneMapping/FinalBlit/selected outline native output and restoration',
              'limits': 'No bitwise pre-migration golden or algorithm-quality/visual acceptance; zero RGB is reported separately from nonzero alpha'}
    (directory / 'rendergraph-editor-analysis.json').write_text(json.dumps(result, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({'status': result['status'], 'native_frames': result['native_frames'], 'failures': failures}, indent=2))
    return bool(failures)


if __name__ == '__main__':
    raise SystemExit(Analyze(Path(sys.argv[1])))
