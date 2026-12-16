"""Own isolated native UV tests under the existing Blender Link machine lock."""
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
    parser.add_argument("--case", choices=("sampler", "buffer"), required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    if not output.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()):
        raise ValueError("Use F: task artifacts")
    output.mkdir(parents=True, exist_ok=False)
    runner.acquire_run_lock(output)
    process = None
    result = {"status": "FAIL", "case": args.case}
    try:
        runner.reject_existing_interactive_processes()
        binary = Path("F:/AiluEngine/artifacts/out/test/bin/x64/debug")
        executable = binary / ("SamplerSmoke.exe" if args.case == "sampler" else "RhiValidation.exe")
        command = ([str(executable), str(output / "native")] if args.case == "sampler" else
                   [str(executable), "--case", "BUFFER-POOL", "--output", str(output / "native")])
        env = os.environ.copy()
        temporary = output / "temp"
        temporary.mkdir()
        env.update(TEMP=str(temporary), TMP=str(temporary), PYTHONDONTWRITEBYTECODE="1")
        result.update(command=command, executable_sha256=hashlib.sha256(executable.read_bytes()).hexdigest())
        started = time.monotonic()
        with (output / "native.log").open("wb") as log:
            process = runner.start_hidden(command, Path(__file__).resolve().parents[2], log, env)
            result["pid"] = process.pid
            result["exit_code"] = process.wait(timeout=900)
        result["elapsed_seconds"] = time.monotonic() - started
        process = None
        if result["exit_code"] != 0:
            raise RuntimeError("Native UV test failed")
        if args.case == "sampler":
            analyzer = Path(__file__).resolve().parents[1] / "AnalyzeSamplerSmoke.py"
            with (output / "analysis.log").open("wb") as log:
                result["analysis_exit_code"] = subprocess.run([os.sys.executable, "-B", str(analyzer), str(output / "native")],
                    stdout=log, stderr=subprocess.STDOUT, env=env, check=False, timeout=60).returncode
            if result["analysis_exit_code"] != 0:
                raise RuntimeError("Sampler capture pixel analysis failed")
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
        result["owned_exited"] = process is None or process.poll() is not None
        (output / "summary.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result))
    if result["status"] != "PASS":
        raise SystemExit(1)


if __name__ == "__main__":
    Main()
