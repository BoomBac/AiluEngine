"""Compare the fixed small material suite with its native before-module capture, using measured A/A noise."""
import argparse
import hashlib
import json
from pathlib import Path

import numpy as np
from material_capture_pixels import LoadFrame


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--before", type=Path, required=True)
    parser.add_argument("--after", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    before_pose = json.loads((args.before / "material_capture.json").read_text())["test_camera"]
    after_pose = json.loads((args.after / "material_capture.json").read_text())["test_camera"]
    # Absolute startup frame differs across owned processes; the capture windows themselves must remain consecutive.
    before_pose.pop("frame", None)
    after_pose.pop("frame", None)
    assert before_pose == after_pose, "Capture camera/config differs"
    report = {"status": "PASS", "before": str(args.before), "after": str(args.after), "checks": [],
              "scope": "Same Debug Engine, before/current Blender modules; no full The Shed visual certification"}
    for name in ("material_albedo", "material_final", "material_albedo_mutated"):
        stacks, hashes = [], []
        dimensions = []
        for stage in (args.before, args.after):
            manifests = list((stage / name).glob("session_*/capture.json"))
            assert len(manifests) == 1, name
            manifest = json.loads(manifests[0].read_text())
            frames = sorted(manifest["frames"], key=lambda item: item["capture_index"])
            assert manifest["state"] == "completed" and len(frames) == 3, name
            assert all(right["engine_frame"] == left["engine_frame"] + 1 for left, right in zip(frames, frames[1:])), name
            paths = [manifests[0].parent / frame["file"] for frame in frames]
            stacks.append(np.stack([LoadFrame(path, manifest) for path in paths]))
            hashes.append([hashlib.sha256(path.read_bytes()).hexdigest() for path in paths])
            dimensions.append([manifest[key] for key in ("width", "height", "format")])
        assert dimensions[0] == dimensions[1] and stacks[0].shape == stacks[1].shape, name
        assert all(np.isfinite(stack).all() for stack in stacks), name
        noise = max(float(np.max(np.abs(stack - stack[0]))) for stack in stacks)
        difference = float(np.max(np.abs(stacks[0] - stacks[1])))
        check = {"capture": name, "measured_aa_max_abs": noise, "ab_max_abs": difference,
                 "tolerance": noise + 2e-6, "byte_identical": hashes[0] == hashes[1], "pass": difference <= noise + 2e-6}
        report["checks"].append(check)
        if not check["pass"]:
            report["status"] = "FAIL"
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2))
    return 0 if report["status"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(Main())
