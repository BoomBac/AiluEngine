"""S7 独立 CLI：只读输入，所有输出必须为全新目录。"""
import argparse
import json
import sys
from pathlib import Path

sys.dont_write_bytecode = True
from adapters import Load
from analysis import CompareBenchmark, FreezeBenchmark, ProfileAnalysis
from report import WriteReports


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    inspect = commands.add_parser("inspect", help="导入 Benchmark 目录、profile.json 或 capture.json")
    inspect.add_argument("input")
    inspect.add_argument("--output", required=True)
    profile = commands.add_parser("profile", help="CPU self/inclusive 热点和原调用链")
    profile.add_argument("input")
    profile.add_argument("--view", choices=("self", "inclusive", "file"), default="self")
    profile.add_argument("--query", default="")
    profile.add_argument("--module")
    profile.add_argument("--minimum-samples", type=int, default=0)
    profile.add_argument("--minimum-share", type=float, default=0)
    profile.add_argument("--output", required=True)
    freeze = commands.add_parser("freeze", help="调用原 CompareBenchmark.Freeze")
    freeze.add_argument("--runs", nargs="+", required=True)
    freeze.add_argument("--output", required=True)
    compare = commands.add_parser("compare", help="调用原 CompareBenchmark.Compare；不更改 oracle")
    compare.add_argument("--baseline", required=True)
    compare.add_argument("--runs", nargs="+", required=True)
    compare.add_argument("--metrics", nargs="+")
    compare.add_argument("--budgets", help="原 oracle 的可选预算 JSON 文件（非回归阈值）")
    compare.add_argument("--output", required=True)
    options = parser.parse_args()
    if options.command == "freeze":
        FreezeBenchmark(options.runs, options.output)
        return 0
    if options.command == "profile":
        value = ProfileAnalysis(options.input, options.view, options.query, options.module, options.minimum_samples, options.minimum_share)
    elif options.command == "compare":
        budgets = json.loads(Path(options.budgets).read_text(encoding="utf-8-sig")) if options.budgets else None
        value = CompareBenchmark(options.baseline, options.runs, options.metrics, budgets)
    else:
        value = Load(options.input)
    WriteReports(value, options.output)
    status = value.get("result", {}).get("status")
    return 2 if status in ("INVALID", "INCOMPARABLE") else 1 if status == "REGRESSION" else 0


if __name__ == "__main__":
    try:
        sys.exit(Main())
    except (OSError, ValueError, KeyError, TypeError) as error:
        print("诊断失败：" + str(error), file=sys.stderr)
        sys.exit(2)
