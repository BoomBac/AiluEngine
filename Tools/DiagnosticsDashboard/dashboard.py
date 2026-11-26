"""S7 独立 CLI：只读输入，所有输出必须为全新目录。"""
import argparse
import json
import sys
from pathlib import Path

sys.dont_write_bytecode = True
from adapters import Load
from analysis import CompareBenchmark, FreezeBenchmark, ProfileAnalysis
from report import WriteReports, CheckCancelled, CancelledError
from bundle import WriteBundle
from capture import LoadFrameCapture, FilterEvents, ExportDot, ReplayImages
from images import InspectImage
from diagnostics import BenchmarkDiagnostics, LoadMemory, History, PsoCapture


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
    capture = commands.add_parser("capture", help="只读 immutable capture 事件、版本依赖和 DOT")
    capture.add_argument("input")
    capture.add_argument("--query", default="")
    capture.add_argument("--event-type")
    capture.add_argument("--state")
    capture.add_argument("--pass-query", default="")
    capture.add_argument("--resource-handle", type=int)
    capture.add_argument("--output", required=True)
    for name in ("image", "replay"):
        image = commands.add_parser(name, help="图像通道/像素/直方图或 ImageCapture 文件序列回放")
        image.add_argument("input")
        image.add_argument("--channel", choices=("r", "g", "b", "a"), default="r")
        image.add_argument("--pixel", type=int, nargs=2)
        image.add_argument("--output", required=True)
    for name in ("diagnostics", "memory", "pso"):
        diagnostic = commands.add_parser(name, help="PSO/显存原始观测或 MemoryDiagnostics 既有离线 oracle")
        diagnostic.add_argument("input")
        diagnostic.add_argument("--output", required=True)
    history = commands.add_parser("history", help="只索引显式输入的 build/capture 历史")
    history.add_argument("--inputs", nargs="+", required=True)
    history.add_argument("--build-id")
    history.add_argument("--capture-id")
    history.add_argument("--output", required=True)
    bundle = commands.add_parser("bundle", help="多个真实输入的离线 HTML/JSON 导航包")
    bundle.add_argument("--inputs", nargs="+", required=True)
    bundle.add_argument("--output", required=True)
    for command in commands.choices.values():
        command.add_argument("--cancel-file", help="标记文件存在时在处理阶段边界取消，退出码130")
    options = parser.parse_args()
    cancel_check = lambda: CheckCancelled(options.cancel_file)
    cancel_check()
    if options.command == "bundle":
        summary = WriteBundle(options.inputs, options.output, cancel_check)
        return 1 if summary["data_failures"] else 0
    if options.command == "freeze":
        FreezeBenchmark(options.runs, options.output)
        return 0
    if options.command == "diagnostics":
        value = BenchmarkDiagnostics(options.input)
    elif options.command == "memory":
        value = LoadMemory(options.input)
    elif options.command == "pso":
        value = PsoCapture(options.input)
    elif options.command == "history":
        value = History(options.inputs)
        value["artifacts"] = [row for row in value["artifacts"] if (not options.build_id or row["build_id"] == options.build_id)
                              and (not options.capture_id or row["capture_id"] == options.capture_id)]
    elif options.command == "capture":
        value = LoadFrameCapture(options.input)
        value["selected_events"] = FilterEvents(value, options.query, options.event_type, options.state)
        value["passes"] = [entry for entry in value["passes"] if options.pass_query.casefold() in entry.get("name", "").casefold()
                           and (options.resource_handle is None or any(access.get("handle_id") == options.resource_handle
                                for access in entry.get("accesses", [])))]
        selected = {"p" + str(entry["id"]) for entry in value["passes"]}
        value["edges"] = [edge for edge in value["edges"] if edge["source"] in selected or edge["target"] in selected]
    elif options.command == "image":
        value = InspectImage(options.input, options.channel, options.pixel)
    elif options.command == "replay":
        value = ReplayImages(options.input, options.channel, options.pixel)
    elif options.command == "profile":
        value = ProfileAnalysis(options.input, options.view, options.query, options.module, options.minimum_samples, options.minimum_share)
    elif options.command == "compare":
        budgets = json.loads(Path(options.budgets).read_text(encoding="utf-8-sig")) if options.budgets else None
        value = CompareBenchmark(options.baseline, options.runs, options.metrics, budgets)
    else:
        value = Load(options.input)
    cancel_check()
    WriteReports(value, options.output, cancel_check=cancel_check)
    if options.command == "capture":
        (Path(options.output) / "capture.dot").write_text(ExportDot(value), encoding="utf-8")
    status = value.get("result", {}).get("status", value.get("status"))
    return 2 if status in ("INVALID", "INCOMPARABLE") else 1 if status in ("REGRESSION", "FAIL") else 0


if __name__ == "__main__":
    try:
        sys.exit(Main())
    except (CancelledError, KeyboardInterrupt):
        print("诊断已取消", file=sys.stderr)
        sys.exit(130)
    except (OSError, ValueError, KeyError, TypeError) as error:
        print("诊断失败：" + str(error), file=sys.stderr)
        sys.exit(2)
