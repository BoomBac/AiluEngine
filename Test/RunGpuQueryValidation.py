"""T3.1 native Query/Fence correctness runner; separate from optimized Engine performance adapters."""
import argparse
import hashlib
import shutil
import time
import uuid
from pathlib import Path
from BenchmarkData import ReadJson, WriteJson
from BenchmarkGpuQueryTests import ValidateRows
from RunBenchmark import Environment, FailureEvidence, GpuLock, Hash, RunProcess, kRepo
import csv


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", required=True, type=Path)
    parser.add_argument("--output-root", required=True, type=Path)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--gbv", action="store_true")
    parser.add_argument("--debug", action="store_true")
    options = parser.parse_args()
    if not 1 <= options.repeats <= 10: raise ValueError("Invalid repeats")
    executable = options.executable.resolve(strict=True)
    root = options.output_root.resolve() / (time.strftime("%Y%m%d-%H%M%S") + "-query-" + uuid.uuid4().hex[:8])
    root.mkdir(parents=True, exist_ok=False)
    sources = ("Test/BenchmarkGpuQueries.h", "Test/GpuTimestampValidation.cpp", "Test/BenchmarkGpuQueryTests.py",
               "Test/RunGpuQueryValidation.py", "Test/RunBenchmark.py", "Test/CpuBenchmark.py", "Test/CMakeLists.txt")
    reports = []
    with FailureEvidence(root), GpuLock():
        environment = Environment(shutil.which("pwsh") or "pwsh")
        hashes = {path: Hash(kRepo / path) for path in sources}
        binary_hash = Hash(executable)
        for relative in sources:
            destination = root / "source" / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(kRepo / relative, destination)
        WriteJson(root / "provenance.json", dict(environment=environment, executable=str(executable), executable_sha256=binary_hash,
                                                source_hashes=hashes, debug=options.debug or options.gbv, gbv=options.gbv,
                                                scope="native identity correctness only; not Engine performance"))
        for repeat in range(1, options.repeats + 1):
            directory = root / f"{repeat:02d}"
            directory.mkdir()
            idle = dict(status="NOT_REQUIRED", reason="Private queue gate deliberately changes scheduling; correctness only, no performance inference")
            WriteJson(directory / "cpu-idle-preflight.json", idle)
            command = [str(executable), "--output", str(directory / "native"), "--warmup", "120", "--samples", "120", "--seed", "17"]
            if options.gbv: command.append("--gbv")
            elif options.debug: command.append("--debug")
            launch = RunProcess(command, directory, 120)
            validation = dict(status=launch["status"], errors=[])
            if launch["status"] == "PASS":
                try:
                    with (directory / "native/gpu-queries.csv").open(newline="") as stream: rows = list(csv.DictReader(stream))
                    native = ReadJson(directory / "native/result.json")
                    validation = ValidateRows(rows, native)
                    if native.get("not_ready_rejections") != 240:
                        validation.update(status="INVALID", errors=validation["errors"] + ["Real incomplete Query rejection count mismatch"])
                    if native["debug_layer"] != (options.debug or options.gbv) or native["gbv"] != options.gbv:
                        validation.update(status="INVALID", errors=validation["errors"] + ["Debug/GBV mode mismatch"])
                    if Hash(executable) != binary_hash or any(Hash(kRepo / path) != value for path, value in hashes.items()):
                        validation.update(status="INVALID", errors=validation["errors"] + ["Sources/binary changed during validation"])
                    validation["native"] = native
                    validation["raw_sha256"] = hashlib.sha256((directory / "native/gpu-queries.csv").read_bytes()).hexdigest()
                except (OSError, ValueError, KeyError) as error:
                    validation = dict(status="INVALID", errors=[str(error)])
            WriteJson(directory / "validation.json", validation)
            reports.append(dict(directory=str(directory), **validation))
            WriteJson(root / "validation.json", dict(status=validation["status"], runs=reports))
            print(str(directory) + " " + validation["status"], flush=True)
            if validation["status"] != "PASS": return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(Main())
