"""在 GPU wrapper 独占预约中运行已注册的 rhi.compute65；不改变 producer 或 oracle。"""
import argparse
import hashlib
import json
import sys
from pathlib import Path

sys.dont_write_bytecode = True
kRoot = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(kRoot / "Test"))
from RunBenchmark import Main as RunBenchmark
from CompareBenchmark import LoadCohort


def BuildIndex(output):
    output = Path(output).resolve(strict=True)
    repeats = list(output.glob("*/rhi.compute65/repeats.json"))
    if len(repeats) != 1:
        raise ValueError("必须有且仅有一份已注册 rhi.compute65 repeats.json")
    value = json.loads(repeats[0].read_text(encoding="utf-8-sig"))
    directories = [Path(item["directory"]).resolve(strict=True) for item in value["runs"]]
    if len(directories) != 3 or len(set(directories)) != 3:
        raise ValueError("需要三份独立重复目录")
    for directory in directories:
        if not directory.is_relative_to(output):
            raise ValueError("重复目录越过证据根")
        for name in ("run.json", "summary.json", "validation.json", "frames.csv"):
            if not (directory / name).is_file():
                raise ValueError("重复结果不完整: " + str(directory / name))
    LoadCohort(directories)  # 原 oracle 验证完整原始结果，索引不降低标准。
    manifest = dict(exit_code=0, directories=[str(path) for path in directories], repeats_source=str(repeats[0]),
                    repeats_sha256=hashlib.sha256(repeats[0].read_bytes()).hexdigest())
    with (output / "benchmark-manifest.json").open("x", encoding="utf-8") as stream:
        json.dump(manifest, stream, indent=2)
    return manifest


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable")
    parser.add_argument("--build-directory")
    parser.add_argument("--output", required=True)
    parser.add_argument("--index-existing", action="store_true", help="仅重建现有完整证据索引；Cpu wrapper 即可，无 GPU 采集")
    options = parser.parse_args()
    output = Path(options.output).resolve()
    if options.index_existing:
        BuildIndex(output)
        return 0
    if not options.executable or not options.build_directory:
        parser.error("采集需要 --executable 和 --build-directory")
    output.mkdir(parents=True, exist_ok=False)
    arguments = ["--case", "rhi.compute65", "--executable", options.executable, "--build-directory", options.build_directory,
                 "--output-root", str(output), "--repeats", "3", "--warmup-frames", "30", "--sample-frames", "60", "--seed", "17"]
    (output / "producer-invocation.json").write_text(json.dumps(dict(producer="Test/RunBenchmark.py", arguments=arguments,
        purpose="S7 实际数据消费/原 oracle 交叉验证；Debug 不作 Release 性能结论"), indent=2, ensure_ascii=False), encoding="utf-8")
    exit_code = RunBenchmark(arguments)
    (output / "producer-result.json").write_text(json.dumps(dict(exit_code=exit_code), indent=2), encoding="utf-8")
    if exit_code:
        return exit_code
    BuildIndex(output)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(Main())
    except (OSError, ValueError, KeyError, TypeError) as error:
        print("RHI 证据索引/采集失败：" + str(error), file=sys.stderr)
        sys.exit(2)
