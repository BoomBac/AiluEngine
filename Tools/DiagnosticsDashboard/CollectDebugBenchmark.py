"""在 wrapper 的 Cpu 预约内调用冻结公开 CPU runner，不修改 producer/cases/oracle。"""
import argparse
import hashlib
import json
import shutil
import sys
from pathlib import Path
from types import SimpleNamespace

sys.dont_write_bytecode = True
kRoot = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(kRoot / "Test"))
from CpuBenchmark import RunCpu
from RunBenchmark import Hash


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", required=True)
    parser.add_argument("--build-directory", required=True)
    parser.add_argument("--output", required=True)
    options = parser.parse_args()
    output = Path(options.output).resolve()
    output.mkdir(parents=True, exist_ok=False)
    executable = Path(options.executable).resolve(strict=True)
    # 原 RunCpu 在最终 binary-integrity check 固定读取 Engine.dll；Debug 实际加载 Engine_d.dll。
    # 本任务私有 binary 目录保留相同字节的兼容别名；绝不替换实际 DLL 或 producer。
    engine = executable.parent / "Engine_d.dll"
    alias = executable.parent / "Engine.dll"
    if alias.exists() and Hash(alias) != Hash(engine):
        raise ValueError("已存在的 Engine.dll 不同，拒绝覆盖")
    if not alias.exists():
        shutil.copyfile(engine, alias)
    cases = json.loads((kRoot / "Test/BenchmarkCases.json").read_text(encoding="utf-8"))["cases"]
    original = cases["cpu.jobs.serial.short"]
    case = dict(original, configuration="Debug")
    invocation = dict(original_case="cpu.jobs.serial.short", original_manifest_sha256=Hash(kRoot / "Test/BenchmarkCases.json"),
                      original_definition=original, diagnostic_definition=case,
                      engine_debug_path=str(engine), engine_debug_sha256=Hash(engine), integrity_alias=str(alias),
                      integrity_alias_sha256=Hash(alias), limitation="仅 Debug correctness；Release 性能和原 Release case 不可比较")
    (output / "diagnostic-invocation.json").write_text(json.dumps(invocation, indent=2, ensure_ascii=False), encoding="utf-8")
    selected = SimpleNamespace(case="s7.cpu.debug.jobs.serial.short", executable=str(executable), build_directory=options.build_directory,
                               output_root=str(output), seed=17, size=1000, workers=4, warmup_frames=120, sample_frames=120, repeats=3,
                               timeout_seconds=120, no_statistics=False, regression_rounds=0)
    exit_code, suite = RunCpu(selected, case)
    (output / "producer-result.json").write_text(json.dumps(dict(exit_code=exit_code, suite=str(suite),
        summary=str(suite / "summary.json")), indent=2), encoding="utf-8")
    if exit_code == 0:
        shutil.copyfile(suite / "summary.json", output / "benchmark-manifest.json")
    return exit_code


if __name__ == "__main__":
    sys.exit(Main())
