"""GPU-free benchmark runner, oracle and comparison checks. Does not launch Editor/Player or a GPU workload."""
import argparse
import json
import subprocess
import sys
from pathlib import Path


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--artifact-root", required=True)
    options = parser.parse_args()
    root = Path(options.artifact_root).resolve()
    if not root.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()): raise ValueError("Use F-drive test artifacts")
    root.mkdir(parents=True, exist_ok=False)
    results = []
    for script in ("CompareBenchmarkTests.py", "CpuBenchmarkTests.py", "BenchmarkCoreTests.py", "E2eBenchmarkTests.py"):
        command = [sys.executable, "-B", str(Path(__file__).with_name(script)), "--artifact-root", str(root / Path(script).stem)]
        with (root / (script + ".log")).open("wb") as log:
            process = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, timeout=180)
        results.append(dict(script=script, exit_code=process.returncode, command=command))
        print(script, process.returncode, flush=True)
    passed = all(item["exit_code"] == 0 for item in results)
    (root / "validation.json").write_text(json.dumps(dict(status="PASS" if passed else "FAIL", results=results,
        scope="Offline GPU-free tests; native GPU and foreground acceptance require a dedicated machine"), indent=2) + "\n", encoding="utf-8")
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(Main())
