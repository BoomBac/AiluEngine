"""S7 只读诊断适配器。输入事实与面板版本身份严格分离。"""
import hashlib
import json
import math
from pathlib import Path

kAdapterVersion = 1
kStatistics = ("mean", "min", "max", "p50", "p95", "p99")


class AdapterError(ValueError):
    pass


def ReadJson(path):
    path = Path(path).resolve(strict=True)
    try:
        with path.open("rb") as stream:
            blob = stream.read(64 * 1024 * 1024 + 1)
        if len(blob) > 64 * 1024 * 1024:
            raise AdapterError("输入超过 64 MiB")
        value = json.loads(blob.decode("utf-8-sig"), parse_constant=lambda token: Reject("非有限 JSON 数值: " + token))
    except (UnicodeError, json.JSONDecodeError) as error:
        raise AdapterError("JSON 文件损坏: " + str(path)) from error
    ValidateNumbers(value)
    if not isinstance(value, dict):
        raise AdapterError("JSON 根节点必须为对象")
    return value, dict(path=str(path), sha256=hashlib.sha256(blob).hexdigest(), bytes=len(blob))


def ValidateNumbers(value):
    if isinstance(value, float) and not math.isfinite(value):
        raise AdapterError("非有限 JSON 数值")
    if isinstance(value, dict):
        for item in value.values():
            ValidateNumbers(item)
    elif isinstance(value, list):
        for item in value:
            ValidateNumbers(item)


def Reject(message):
    raise AdapterError(message)


def Number(value, label, integer=False):
    if isinstance(value, bool) or not isinstance(value, (int, float)) or not math.isfinite(value) or value < 0:
        raise AdapterError("无效非负数值: " + label)
    if integer and not isinstance(value, int):
        raise AdapterError("必须为整数: " + label)
    return value


def Version(value, expected):
    if type(value.get("schema_version")) is not int or value["schema_version"] != expected:
        raise AdapterError("不支持的 schema_version")


def Metadata(run=None):
    run = run or {}
    return dict(measured_git_sha=run.get("git_sha") or None, dirty=run.get("dirty"), build=run.get("build"),
                machine=run.get("hardware"), driver=(run.get("hardware") or {}).get("driver"),
                missing=[name for name, value in (("measured_git_sha", run.get("git_sha")), ("build", run.get("build")),
                                                  ("machine", run.get("hardware"))) if not value])


def Envelope(kind, sources, metadata):
    return dict(dashboard_schema_version=kAdapterVersion, kind=kind, sources=sources, metadata=metadata, warnings=[])


def LoadBenchmark(directory):
    directory = Path(directory)
    run, run_source = ReadJson(directory / "run.json")
    summary, summary_source = ReadJson(directory / "summary.json")
    Version(run, 1)
    Version(summary, 1)
    if not isinstance(run.get("case"), dict) or not isinstance(summary.get("metrics"), dict):
        raise AdapterError("缺少 case/metrics")
    result = Envelope("benchmark-v1", [run_source, summary_source], Metadata(run))
    result.update(case=run["case"], run_id=run.get("run_id"), repeat_id=run.get("repeat_id"), status=summary.get("status"), metrics={})
    for name, metric in sorted(summary["metrics"].items()):
        if not isinstance(metric, dict) or metric.get("unit") not in ("ms", "bytes", "count"):
            raise AdapterError("未知指标单位: " + name)
        if not metric.get("scope") or not metric.get("source"):
            raise AdapterError("指标缺少 scope/source: " + name)
        if metric.get("availability") not in ("available", "unavailable"):
            raise AdapterError("未知指标 availability: " + name)
        available = metric["availability"] == "available"
        statistics = {}
        for key in kStatistics:
            value = metric.get(key)
            statistics[key] = Number(value, name + "." + key) if available else None
        result["metrics"][name] = dict(unit=metric["unit"], scope=metric["scope"], source=metric["source"],
                                       availability=metric["availability"], statistics=statistics,
                                       reason=metric.get("unavailable_reason"), counts={key: metric.get(key) for key in
                                       ("count", "invalid_count", "unavailable_count", "missing_count")})
    result["warnings"].append("CPU work sum、CPU span、frame wall 与 GPU queue elapsed 不可相加；queue elapsed 不是 GPU busy。")
    result["warnings"].append("读取 summary 不代表正确性验收；正式对比必须通过既有 CompareBenchmark oracle。")
    return result


def LoadProfile(path):
    value, source = ReadJson(path)
    if value.get("generator") != "DiagSessionProfiler" or "schema_version" in value:
        raise AdapterError("只支持源码已核实的 DiagSessionProfiler legacy 输出")
    capture = value.get("capture")
    if not isinstance(capture, dict) or not isinstance(value.get("process"), dict):
        raise AdapterError("缺少 capture/process")
    for key in ("duration_seconds", "sample_interval_ms", "target_samples", "stack_coverage"):
        Number(capture.get(key), key)
    if capture["stack_coverage"] > 1 or capture["sample_interval_ms"] <= 0:
        raise AdapterError("无效采样间隔/栈覆盖率")
    result = Envelope("diagsession-legacy-v1", [source], Metadata())
    for key in ("source", "capture", "process", "symbol_sources", "components", "modules", "threads", "self_by_function",
                "self_by_file_line", "inclusive_by_function", "chains", "timeline_100ms"):
        result[key] = value.get(key)
    for key in ("self_by_function", "self_by_file_line", "inclusive_by_function"):
        rows = result[key]
        if rows is not None:
            if not isinstance(rows, list):
                raise AdapterError("热点表必须为数组")
            for row in rows:
                if not isinstance(row, dict):
                    raise AdapterError("热点行必须为对象")
                Number(row.get("samples"), key + ".samples", True)
                Number(row.get("share"), key + ".share")
    result["warnings"].append("legacy producer 不记录被测 SHA/构建/驱动；采样 CPU self 与 inclusive 分开，采样估计不是 wall time。")
    result["warnings"].append("既有表可能已被 --top 截断；threads 是聚合值，不能推导每个热点的分线程样本。")
    return result


def ResolvePayload(manifest, filename):
    root = Path(manifest).resolve().parent
    candidate = (root / filename).resolve()
    if not candidate.is_relative_to(root) or candidate == root:
        raise AdapterError("捕获文件越过 manifest 目录")
    return candidate


def LoadImageCapture(path):
    value, source = ReadJson(path)
    if "schema_version" in value or value.get("output_format") not in ("png", "dds"):
        raise AdapterError("未知 ImageCapture 格式/版本")
    for key in ("frame_count", "frame_interval", "width", "height", "format", "mip_count", "array_size"):
        Number(value.get(key), key, True)
    if value["frame_interval"] <= 0 or (value.get("state") == "completed" and (value["width"] <= 0 or value["height"] <= 0)):
        raise AdapterError("捕获尺寸/间隔必须为正数")
    if value.get("state") not in ("completed", "failed", "cancelled", "capturing", "pending", "finalizing"):
        raise AdapterError("未知 ImageCapture 状态")
    frames = value.get("frames")
    if not isinstance(frames, list):
        raise AdapterError("缺少 frames")
    result = Envelope("image-capture-legacy-v1", [source], Metadata())
    result.update(capture={key: value.get(key) for key in value if key != "frames"}, frames=[])
    indices = set()
    for frame in sorted(frames, key=lambda row: row.get("capture_index", -1)):
        index = Number(frame.get("capture_index"), "capture_index", True)
        Number(frame.get("engine_frame"), "engine_frame", True)
        if index in indices or not isinstance(frame.get("file"), str):
            raise AdapterError("重复索引或缺少文件名")
        indices.add(index)
        payload = ResolvePayload(path, frame["file"])
        item = dict(frame, path=str(payload), available=payload.is_file())
        result["frames"].append(item)
    result["warnings"].append("ImageCapture 清单仅证明图像传输；没有 FrameDebugger 事件、pass 依赖或实际视觉验收。")
    result["capabilities"] = {name: dict(availability="unavailable", reason="当前公共文件没有该数据") for name in
                              ("frame_events", "render_graph", "pso", "resource_lifetime", "gpu_busy")}
    return result


def Load(path, kind="auto"):
    path = Path(path)
    if path.is_dir():
        return LoadBenchmark(path)
    value, _ = ReadJson(path)
    if kind == "profile" or value.get("generator") == "DiagSessionProfiler":
        return LoadProfile(path)
    if kind == "capture" or "frames" in value:
        return LoadImageCapture(path)
    raise AdapterError("未知数据格式")


def ConvertUnit(value, source_unit, target_unit):
    """仅展示层换算；调用方仍保留原值与 source_unit，绝不重写测量口径。"""
    Number(value, "unit conversion")
    dimensions = {"us": ("time", .001), "ms": ("time", 1), "s": ("time", 1000),
                  "bytes": ("memory", 1), "KiB": ("memory", 1024), "MiB": ("memory", 1024 ** 2), "GiB": ("memory", 1024 ** 3),
                  "count": ("count", 1)}
    if source_unit not in dimensions or target_unit not in dimensions or dimensions[source_unit][0] != dimensions[target_unit][0]:
        raise AdapterError("不兼容的单位换算")
    converted = value * dimensions[source_unit][1] / dimensions[target_unit][1]
    Number(converted, "converted value")
    return dict(source_value=value, source_unit=source_unit, value=converted, unit=target_unit)
