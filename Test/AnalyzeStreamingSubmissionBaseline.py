"""Recompute asynchronous CPU baselines and verify frozen inputs across configurations."""
import argparse
import re
import statistics
from pathlib import Path

from BenchmarkData import ReadJson, WriteJson
from CpuBenchmark import CpuIdleAccepted
from RunBenchmark import Hash
from RunStreamingSubmissionBaseline import Analyze


def Summarize(roots, output):
    baselines = [ReadJson(root / "baseline.json") for root in roots]
    reference = baselines[0]["source_hashes"]
    native_sources = [name for name in reference if name.endswith((".cpp", ".h", ".hpp"))]
    if any(baseline["source_hashes"].get(name) != reference[name] for baseline in baselines for name in native_sources):
        raise ValueError("Native sources changed between configurations")
    report = dict(status="PASS", same_native_source=True, roots=[str(root) for root in roots], rows=[], samples=0, input_verification=[], errors=[])
    reference_inputs = {}
    for baseline in baselines:
        if baseline["status"] != "PASS" or len(baseline["runs"]) != 9:
            raise ValueError("Incomplete cohort")
        for case in sorted({run["case"] for run in baseline["runs"]}):
            runs = [run for run in baseline["runs"] if run["case"] == case]
            if len(runs) != 3:
                raise ValueError("Expected three independent repeats")
            for run in runs:
                directory = Path(run["directory"])
                computed = Analyze(directory, 300)
                if computed != run["summary"] or computed != ReadJson(directory / "summary.json"):
                    raise ValueError("Recomputed statistics differ: " + str(directory))
                native, stage = ReadJson(directory / "run.json"), ReadJson(directory / "stage.json")
                if native["exit_code"] != 0 or not CpuIdleAccepted(ReadJson(directory / "cpu-idle-preflight.json")):
                    raise ValueError("Exit/CPU idle gate failed")
                if computed["metrics"]["pso_miss_count"]["max"] != 0 or computed["metrics"]["pso_skip_count"]["max"] != 0:
                    raise ValueError("PSO work was not warm")
                for name, expected in native["input_hashes"].items():
                    if Hash(directory / "inputs" / name) != expected:
                        raise ValueError("Captured input hash differs: " + name)
                log = (directory / "runtime/FileAppender_log.txt").read_text(encoding="utf-8-sig", errors="replace")
                loaded_plugins = sorted(re.findall(r"\[Plugin\] Loaded (\S+) \(([^)]+)\)", log))
                control = dict(scene_sha256=stage["scene_sha256"], engine_config=native["engine_config"],
                               editor_config=native["editor_config"], dock_sha256=native["input_hashes"]["dock_layout.json"],
                               loaded_plugins=loaded_plugins)
                reference_inputs.setdefault(case, control)
                if reference_inputs[case] != control:
                    raise ValueError("Scene/config inputs differ: " + case)
                errors = [line for line in log.splitlines()
                          if any(marker in line for marker in ("[ERROR]", "[FATAL]", "ASSERT FAILED"))]
                if errors:
                    report["errors"].append(dict(directory=str(directory), count=len(errors), first_errors=errors[:3]))
                report["samples"] += computed["samples"]
                report["input_verification"].append(dict(directory=str(directory), scene_sha256=stage["scene_sha256"],
                                                          input_hashes=native["input_hashes"], loaded_plugins=loaded_plugins, status="PASS"))
            metrics = {}
            for name in runs[0]["summary"]["metrics"]:
                points = [run["summary"]["metrics"][name] for run in runs]
                metrics[name] = dict(p50_runs=[point["p50"] for point in points], p95_runs=[point["p95"] for point in points],
                                     median_p50=statistics.median(point["p50"] for point in points),
                                     median_p95=statistics.median(point["p95"] for point in points),
                                     min=min(point["min"] for point in points), max=max(point["max"] for point in points))
            native = ReadJson(Path(runs[0]["directory"]) / "run.json")
            report["rows"].append(dict(configuration=baseline["configuration"], case=case, repeats=3, samples=900,
                                       metrics=metrics, build=native["build"]))
    report["runtime_error_marker_count"] = sum(item["count"] for item in report["errors"])
    if report["errors"]:
        report["status"] = "REVIEW_REQUIRED"
    output.mkdir(parents=True, exist_ok=False)
    WriteJson(output / "report.json", report)
    lines = ["# Streaming Render Submission — Debug / Develop CPU baseline", "",
             "同一 M1 dirty 原生源码与同一份冻结场景。每项 3 个独立进程，每进程 180 主线程预热帧、300 个样本；无 GPU/图像采集。", "",
             "下表为 3 次运行各自 P50/P95 的中位数，单位 ms；不合并 900 帧重算分位数。", "",
             "| Configuration | Case | Frame P50 | Frame P95 | Record sum P50 | Submit CPU P50 | First submit P50 | SceneDraw |",
             "|---|---|---:|---:|---:|---:|---:|---:|"]
    for row in report["rows"]:
        m = row["metrics"]
        values = [m[name]["median_p50"] for name in ("frame_interval_ms", "recording_sum_ms", "submission_sum_ms", "first_submit_ms")]
        lines.append(f"| {row['configuration']} | {row['case']} | {values[0]:.3f} | {m['frame_interval_ms']['median_p95']:.3f} | "
                     f"{values[1]:.3f} | {values[2]:.3f} | {values[3]:.3f} | {m['scene_draw_count']['median_p50']:.0f} |")
    lines += ["", f"Status: {report['status']}; samples={report['samples']}; runtime error markers={report['runtime_error_marker_count']}.", "",
              "主线程间隔包含等待与 Present；native/batch work sum 可重叠，不是整帧 CPU busy。异步快照引用上一逻辑应用帧；",
              "本次主帧 180..479，快照 179..478，不将主线程间隔和后端累计作为同帧可相加数据。", "",
              "Develop=RelWithDebInfo，Engine /Od、Editor /O1；Debug Engine/Editor /Od。两者分别作为后续同配置 A/B 基线，不是 Release 收益声明。",
              "Profiler/Tracy 编译开关和实际 Optimization 保存在 report.json；没有连接 Tracy 采样。", "",
              "SW_HIDE 是启动请求，未持续验证原生窗口可见性/前台。CPU idle 只是启动前门禁；未锁频或持续控制温度与背景负载。", "",
              "旧 stage.json 的 runtime 路径别名可能保留 staging 前配置索引；本报告以 run.json.input_hashes 与 inputs/ 为准重新校验实际输入。",
              "已修正未来 runner 的路径别名。原始数据未覆盖。退出时保留 Type::InitBaseTypeInfo 现有分配泄漏警告，不作 leak-free/GPU 正确性验收。", "",
              "冻结程序、配置、场景、源码与原始 CSV："]
    lines.extend("- " + str(root) for root in roots)
    (output / "report.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("roots", nargs="+", type=Path)
    parser.add_argument("--output", required=True, type=Path)
    options = parser.parse_args()
    report = Summarize(options.roots, options.output)
    print((options.output / "report.md").read_text(encoding="utf-8"))
    raise SystemExit(0 if report["status"] == "PASS" else 1)
