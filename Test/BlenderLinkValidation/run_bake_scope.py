"""Isolated Blender-only bake scope tests using the existing machine-wide validation lock."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import time

import runner


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--blender", type=Path, default=Path("D:/blender5.0/blender.exe"))
    parser.add_argument("--source-blend", type=Path)
    parser.add_argument("--scripts", nargs="+", default=["texture_processing_smoke", "channel_routing_smoke", "identity_uv_routing"])
    args = parser.parse_args()
    if args.source_blend and args.scripts != ["import_analyzer_report"]:
        raise ValueError("A source blend is permitted only for the read-only analyzer report")
    output = args.output.resolve()
    if not output.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()):
        raise ValueError("Use the task-specific F: artifact root")
    output.mkdir(parents=True, exist_ok=False)
    runner.acquire_run_lock(output)
    result = {"status": "FAIL", "tests": [], "cleanup_errors": []}
    process = None
    try:
        runner.reject_existing_interactive_processes()
        env = os.environ.copy()
        temporary = output / "temp"
        temporary.mkdir()
        env.update(TEMP=str(temporary), TMP=str(temporary), PYTHONDONTWRITEBYTECODE="1", AILU_BLENDER_BAKE_PNG_PROCESS="0")
        for name in args.scripts:
            script = Path(__file__).with_name(name + ".py")
            if not script.is_file() or script.parent != Path(__file__).parent:
                raise ValueError("Unknown local script: " + name)
            source = [str(args.source_blend.resolve())] if args.source_blend else []
            command = [str(args.blender), "--background", "--factory-startup", "--disable-autoexec", *source, "--python-exit-code", "1",
                       "--python", str(script), "--", str(output / name)]
            started = time.monotonic()
            with (output / (name + ".log")).open("wb") as log:
                process = runner.start_hidden(command, Path(__file__).resolve().parents[2], log, env)
                entry = {"name": name, "pid": process.pid, "command": command,
                         "script_sha256": hashlib.sha256(script.read_bytes()).hexdigest()}
                result["tests"].append(entry)
                entry["exit_code"] = process.wait(timeout=600)
                entry["elapsed_seconds"] = time.monotonic() - started
            process = None
            report = output / name / "summary.json"
            if report.is_file():
                entry["summary"] = str(report)
                entry["status"] = json.loads(report.read_text(encoding="utf-8"))["status"]
            if entry["exit_code"] != 0 or entry.get("status") != "PASS":
                raise RuntimeError("Blender test failed: " + name)
        result["status"] = "PASS"
    except Exception as error:
        result["error"] = str(error)
    finally:
        if process is not None and process.poll() is None:
            process.terminate()
            try:
                process.wait(timeout=30)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=30)
        runner.release_run_lock()
        result["production_hashes"] = {str(path): hashlib.sha256(path.read_bytes()).hexdigest()
            for path in sorted((Path(__file__).resolve().parents[2] / "Tools/Blender/ailu_live_link").glob("*.py"))}
        (output / "summary.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps({"status": result["status"], "tests": [{key: entry.get(key) for key in ("name", "exit_code", "status")}
                       for entry in result["tests"]], "error": result.get("error")}))
    if result["status"] != "PASS":
        raise SystemExit(1)


if __name__ == "__main__":
    Main()
