"""按既有 Gate 顺序执行 S7 全部 CPU/offline 回归；真实 GPU producer 不重跑。"""
import argparse
import json
import subprocess
import sys
from pathlib import Path

sys.dont_write_bytecode = True


def Main():
    parser = argparse.ArgumentParser()
    for name in ("output", "profile", "capture", "benchmark", "native-executable"):
        parser.add_argument("--" + name, required=True)
    options = parser.parse_args()
    output = Path(options.output)
    output.mkdir(parents=True, exist_ok=False)
    results = []
    scripts = (("m0", "test_adapters.py"), ("m1", "test_analysis.py"), ("m2", "test_capture.py"),
               ("m3", "test_history.py"), ("m4", "test_delivery.py"))
    for milestone, name in scripts:
        arguments = [sys.executable, "-X", "utf8", "-B", str(Path(__file__).with_name(name)), "--output", str(output / milestone),
                     "--profile", options.profile, "--capture", options.capture]
        if milestone in ("m1", "m3", "m4"):
            arguments += ["--benchmark", options.benchmark]
        if milestone == "m2":
            arguments += ["--native-executable", options.native_executable]
        child = subprocess.run(arguments, capture_output=True, timeout=120)
        (output / (milestone + ".stdout.log")).write_bytes(child.stdout)
        (output / (milestone + ".stderr.log")).write_bytes(child.stderr)
        path = output / milestone / "validation.json"
        value = json.loads(path.read_text(encoding="utf-8")) if path.is_file() else dict(status="FAIL", tests=0)
        results.append(dict(milestone=milestone, exit_code=child.returncode, validation=value, arguments=arguments))
        if child.returncode:
            break
    passed = len(results) == 5 and all(row["exit_code"] == 0 and row["validation"]["status"] == "PASS" for row in results)
    summary = dict(status="PASS" if passed else "FAIL", tests=sum(row["validation"]["tests"] for row in results), results=results,
                   source_gpu_measurements=options.benchmark, gpu_producer_rerun=False)
    (output / "validation.json").write_text(json.dumps(summary, indent=2, ensure_ascii=False), encoding="utf-8")
    print(json.dumps(dict(status=summary["status"], tests=summary["tests"])))
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(Main())
