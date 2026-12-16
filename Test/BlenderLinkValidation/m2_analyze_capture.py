"""Independent material-factor visibility/continuity check for the bounded M2 native fixture."""
import json
from pathlib import Path
import sys

import numpy as np
from material_capture_pixels import LoadFrame


stage = Path(sys.argv[1])
report = {"status": "PASS", "checks": [], "scope": "Material factor GBuffer ROI; no final lighting or DXR alpha certification"}
source = json.loads((stage / "material_reference.json").read_text())
observer = json.loads((stage / "m2_scene_invalidation.json").read_text())
arrays = []
for name in ("m2_baseline_albedo", "m2_factor_albedo"):
    manifests = list((stage / name).glob("session_*/capture.json"))
    assert len(manifests) == 1, name
    manifest = json.loads(manifests[0].read_text())
    frames = sorted(manifest["frames"], key=lambda item: item["capture_index"])
    assert manifest["state"] == "completed" and len(frames) == 3, name
    assert all(right["engine_frame"] == left["engine_frame"] + 1 for left, right in zip(frames, frames[1:])), name
    stack = np.stack([LoadFrame(manifests[0].parent / frame["file"], manifest) for frame in frames])
    assert np.isfinite(stack).all(), name
    arrays.append(stack)
    report["checks"].append({"name": name + "_finite_contiguous", "pass": True,
                             "engine_frames": [frame["engine_frame"] for frame in frames]})
assert arrays[0].shape == arrays[1].shape
vp = np.asarray(observer["capture_camera"]["vp_stable"]).reshape(4, 4)
for marker_name in ("OrdinaryMulti.left", "OrdinaryMulti.right"):
    marker = next(marker for marker in source["markers"] if marker["name"] == marker_name)
    clip = np.asarray([*marker["position"], 1]) @ vp
    ndc = clip[:3] / clip[3]
    height, width = arrays[0].shape[1:3]
    x, y = int(round((ndc[0] * .5 + .5) * width)), int(round((.5 - ndc[1] * .5) * height))
    assert clip[3] > 0 and 3 <= x < width - 3 and 3 <= y < height - 3
    before, after = [np.median(array[:, y - 3:y + 4, x - 3:x + 4, :3], axis=(0, 1, 2)) for array in arrays]
    if marker_name.endswith("left"):
        passed = before[0] > .9 and .05 < after[0] < before[0] - .1 and np.max(after[1:]) < .05
    else:
        passed = before[1] > .9 and np.max(np.abs(before - after)) <= 2e-6
    report["checks"].append({"name": marker_name, "pixel": [x, y], "before": before.tolist(), "after": after.tolist(), "pass": bool(passed)})
    if not passed:
        report["status"] = "FAIL"
(stage / "m2_capture_assertions.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
print(json.dumps(report))
raise SystemExit(0 if report["status"] == "PASS" else 1)
