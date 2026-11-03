"""Check actual PIX replay events against the independent two-window fixture input."""
import csv
import hashlib
import json
import sys
from pathlib import Path


def Analyze(directory):
    def ReadJson(name):
        return json.loads((directory / name).read_text(encoding="utf-8-sig"))

    failures = []
    result, run, fixture = (ReadJson(name) for name in ("result.json", "run-summary.json", "pix-multiwindow.json"))
    if result["status"] != "PASS" or run["ExitCode"] != 0 or run["TimedOut"]:
        failures.append("Fixture did not finish successfully")
    if result["validation"]["errors"] or not result["validation"]["complete_message_evidence"]:
        failures.append("Native validation failed or message evidence is incomplete")
    if not all(row["Unchanged"] for row in ReadJson("workspace-integrity.json")):
        failures.append("Protected workspace files changed")
    with (directory / "pix-windows.csv").open(encoding="utf-8-sig", newline="") as stream:
        windows = list(csv.DictReader(stream))
    if [(row["frame"], row["window_ordinal"]) for row in windows] != [("0", "0"), ("0", "1"), ("1", "0"), ("1", "1")]:
        failures.append("Missing or reordered independent window inputs")
    if len(windows) != 4 or fixture["target_ordinal"] != 1 or int(windows[-1]["hwnd"]) != fixture["target_hwnd"]:
        failures.append("Capture target is not the second registered window")
    replay = ReadJson("replay/run-summary.json")
    capture = directory / fixture["capture_file"]
    if replay["ExitCode"] != 0 or hashlib.sha256(capture.read_bytes()).hexdigest().upper() != replay["CaptureSHA256"]:
        failures.append("Actual GPU replay failed or belongs to another capture")
    with (directory / "replay/events.csv").open(encoding="utf-8-sig", newline="") as stream:
        events = [row[2].strip() for row in list(csv.reader(stream))[1:] if len(row) >= 3]
    clears = [index for index, name in enumerate(events) if name == "ClearRenderTargetView"]
    presents = [index for index, name in enumerate(events) if name == "Present"]
    if len(clears) != 2 or len(presents) != 2 or (clears and presents and max(clears) >= min(presents)):
        failures.append("Actual capture must include two clears followed by both window Presents")
    if capture.stat().st_size != fixture["capture_bytes"] or fixture["capture_bytes"] <= 0:
        failures.append("Capture changed or is empty")
    analysis = dict(status="FAIL" if failures else "PASS", failures=failures, present_events=len(presents), clear_events=len(clears),
                    target_hwnd=fixture["target_hwnd"], engine_sha256=run["EngineSHA256"],
                    scope="Actual PIX event-list export and separate successful GPU playback; not a whole-Editor visual acceptance")
    (directory / "replay-analysis.json").write_text(json.dumps(analysis, indent=2), encoding="utf-8")
    print(json.dumps(analysis))
    return bool(failures)


if __name__ == "__main__":
    raise SystemExit(Analyze(Path(sys.argv[1])))
