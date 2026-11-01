"""Check graphics-stage storage writes and preserved 3D slices against an independent float4 oracle."""
import csv
import json
import sys
from pathlib import Path


def ReadJson(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def ReadCsv(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        return list(csv.DictReader(stream))


def AnalyzeGraphicsUav(directory):
    failures = []

    def Check(condition, description):
        if not condition:
            failures.append(description)

    run, result = ReadJson(directory / "run-summary.json"), ReadJson(directory / "result.json")
    detail = ReadJson(directory / "binding-graphics-uav.json")
    rows = ReadCsv(directory / "binding-graphics-uav.csv")
    storage = ReadCsv(directory / "binding-graphics-uav-samples.csv")
    attachment = ReadCsv(directory / "binding-graphics-uav-attachment.csv")
    Check(run["ExitCode"] == 0 and not run["TimedOut"], "completed native run")
    Check(result["case_id"] == "BIND-GRAPHICS-UAV" and result["status"] == detail["status"] == "PASS", "graphics UAV fixture passed")
    Check(result["validation"]["errors"] == 0 and result["validation"]["debug_layer"], "native Debug layer has no errors")
    Check(detail["checks"] == len(rows) and len(rows) >= 19 and
          all(row["result"] == "PASS" and int(row["check"]) == index + 1 for index, row in enumerate(rows)), "complete ordered assertions")
    Check(detail["draws"] == ReadJson(directory / "binding-graphics-uav-draw.json")["draws"] == 1, "one actual native draw")
    Check(detail["gpu_cases"] == 3 and detail["storage_cases"] == 2 and detail["verified_storage_texels"] == 64 and
          detail["verified_attachment_texels"] == 16 and detail["written_3d_slice"] == 1 and detail["untouched_3d_slices"] == [0, 2],
          "2D storage, 3D storage with preserved slices and separate color output")
    expected_coordinates = {(dimension, x, y, z, channel) for dimension, depth in (("2D", 1), ("3D", 3))
                            for z in range(depth) for y in range(4) for x in range(4) for channel in range(4)}
    actual_coordinates = {(row["dimension"], int(row["x"]), int(row["y"]), int(row["z"]), int(row["channel"])) for row in storage}
    Check(len(storage) == 256 and actual_coordinates == expected_coordinates, "all storage texels and channels read exactly once")
    for row in storage:
        values = (.125, .375, .625, 1.0) if row["dimension"] == "2D" else (
            (.25, .5, .75, 1.0) if int(row["z"]) == 1 else (.0625, .1875, .3125, .4375))
        expected = values[int(row["channel"])]
        coordinate = (row["dimension"], row["x"], row["y"], row["z"], row["channel"])
        Check(float(row["actual"]) == float(row["expected"]) == expected, "independent storage value " + str(coordinate))
    attachment_coordinates = {(int(row["x"]), int(row["y"]), int(row["channel"])) for row in attachment}
    Check(len(attachment) == 64 and attachment_coordinates == {(x, y, channel) for y in range(4) for x in range(4) for channel in range(4)},
          "all separate color attachment texels read exactly once")
    Check(all(float(row["actual"]) == float(row["expected"]) == (.875, .625, .375, 1.0)[int(row["channel"])] for row in attachment),
          "independent color attachment output")
    Check(all(row["Unchanged"] for row in ReadJson(directory / "workspace-integrity.json")), "workspace unchanged")
    report = {"status": "FAIL" if failures else "PASS", "failures": failures, "checks": len(rows), "storage_texels": 64,
              "storage_components": len(storage), "attachment_texels": 16, "gpu_cases": detail["gpu_cases"],
              "engine_sha256": run["EngineSHA256"], "gpu_based_validation": result["validation"]["gpu_based_validation"]}
    (directory / "binding-graphics-uav-analysis.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))
    return report


if __name__ == "__main__":
    raise SystemExit(AnalyzeGraphicsUav(Path(sys.argv[1]))["status"] != "PASS")
