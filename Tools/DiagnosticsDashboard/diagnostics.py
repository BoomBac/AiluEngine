"""M3：PSO 原始观测、现有显存 oracle 与按真实来源分离的历史索引。"""
import csv
import hashlib
import json
import subprocess
import sys
from pathlib import Path
from adapters import AdapterError, Envelope, Load, LoadBenchmark, Metadata, Number, ReadJson, Version
from capture import LoadFrameCapture

kPsoResults = ("not_required", "cache_hit", "cache_miss", "not_ready", "creation_requested")


def PsoCapture(path):
    capture = LoadFrameCapture(path)
    rows = capture.get("pso_lookups")
    if rows is None:
        return dict(dashboard_schema_version=1, kind="pso-capture-v1", capture=capture, availability="deferred", observations=[])
    observations = []
    keys = set()
    for row in rows:
        key = tuple(row.get(field) for field in ("current_hash_high", "current_hash_low"))
        if None not in key:
            keys.add(key)
        code = row.get("lookup_result")
        observations.append(dict(row, result=kPsoResults[code] if type(code) is int and 0 <= code < len(kPsoResults) else "unavailable"))
    return dict(dashboard_schema_version=1, kind="pso-capture-v1", capture=capture, availability="available", observations=observations,
                distinct_observed_keys=len(keys), skipped_pso_events=sum(row["execution_state"] == "skipped_pso_not_ready" for row in capture["events"]),
                compiled_pso_count=None, compilation_time_ms=None,
                warnings=["lookup/creation_requested 不是成功编译数量；distinct observed keys 不是全局 PSO cache 总数。"])


def BenchmarkDiagnostics(directory):
    directory = Path(directory)
    benchmark = LoadBenchmark(directory)
    run, _ = ReadJson(directory / "run.json")
    rows, sources = [], list(benchmark["sources"])
    if run["case"].get("adapter") == "rhi":
        path = directory / "native/frame-metrics.csv"
        blob = path.read_bytes()
        sources.append(dict(path=str(path.resolve()), sha256=hashlib.sha256(blob).hexdigest()))
        with path.open(encoding="utf-8-sig", newline="") as stream:
            for raw in csv.DictReader(stream):
                if raw.get("warmup") != "0":
                    continue
                frame = dict(source_frame_id=int(raw["frame"]))
                for key in ("pso_lookups", "pso_hits", "pso_misses", "pso_compiles_total", "pso_compile_failures_total"):
                    frame[key] = Number(int(raw[key]), key, True) if raw.get(key) not in (None, "") else None
                rows.append(frame)
    memory = [dict(name=name, **metric) for name, metric in benchmark["metrics"].items() if metric["unit"] == "bytes"]
    cumulative = {}
    for key in ("pso_compiles_total", "pso_compile_failures_total"):
        values = [row[key] for row in rows if row[key] is not None]
        cumulative[key] = dict(first=values[0] if values else None, last=values[-1] if values else None,
                               observed_delta=values[-1] - values[0] if values and all(a <= b for a, b in zip(values, values[1:])) else None,
                               unit="count", source="native/frame-metrics.csv." + key,
                               scope="producer cumulative counter endpoints within selected sample rows; excludes earlier initialization/warmup")
    return dict(dashboard_schema_version=1, kind="benchmark-diagnostics-v1", sources=sources, metadata=benchmark["metadata"],
                case=benchmark["case"], pso_frames=rows, pso_cumulative=cumulative, memory_observations=memory,
                resident_bytes=None, physical_allocated_bytes=None, estimated_bytes=None,
                warnings=["DXGI local usage/budget、process working set/private commit 是不同域，不能相加或互相命名为 resident/allocated。",
                          "没有 PSO skip 列的 RHI 输出不推断 skip；缺编译耗时/全局 cache 数量为 deferred。"])


def Unwrap(value):
    return value.get("value") if isinstance(value, dict) and "value" in value and "reason" in value else value


def LoadMemory(directory):
    directory = Path(directory).resolve()
    snapshot, source = ReadJson(directory / "memory.json")
    manifest, manifest_source = ReadJson(directory / "manifest.json")
    Version(snapshot, 1)
    Version(manifest, 1)
    if not isinstance(snapshot.get("metrics"), list) or not snapshot.get("run_id") or not snapshot.get("snapshot_id"):
        raise AdapterError("Memory Diagnostics snapshot 缺少指标/身份")
    observations = []
    for row in snapshot["metrics"]:
        copied = dict(row)
        value = row.get("value")
        if value is not None:
            if row.get("unit") in ("bytes", "count"):
                if not isinstance(value, str) or not value.isdecimal() or int(value) >= 2 ** 64:
                    raise AdapterError("Memory uint64 指标必须为精确十进制字符串")
                copied["numeric_value"] = int(value)
            elif row.get("unit") == "seconds":
                copied["numeric_value"] = Number(value, "seconds")
            else:
                raise AdapterError("未知 memory unit")
        else:
            copied["numeric_value"] = None
        observations.append(copied)
    bridge = Path(__file__).with_name("MemoryOracleBridge.py")
    child = subprocess.run([sys.executable, "-B", str(bridge), str(directory)], capture_output=True, timeout=30)
    if child.returncode:
        raise AdapterError("既有 memory oracle 失败: " + child.stderr.decode("utf-8", "replace"))
    original = json.loads(child.stdout.decode("utf-8-sig"))
    build = manifest.get("build") or {}
    metadata = Metadata(dict(git_sha=Unwrap(build.get("git_sha")), hardware=manifest.get("host")))
    metadata["build"] = build
    metadata["driver"] = Unwrap((manifest.get("host") or {}).get("driver"))
    result = Envelope("memory-diagnostics-v1", [source, manifest_source], metadata)
    result.update(run_id=snapshot["run_id"], snapshot_id=snapshot["snapshot_id"], collection=snapshot.get("collection"),
                  process=snapshot.get("process"), observations=observations, engine_reconciliation=original,
                  resident_bytes=None, physical_allocated_bytes=None,
                  warnings=["原始 exact/correlated/inferred、domain/scope/source/availability 保留；缺 resident 数据不变为 0。",
                            "现有 memory oracle 输出原样保留；各域不相加。Engine inventory native backing 不等于 OS residency。"])
    for name in ("engine_stats.json", "engine_inventory.json"):
        path = directory / "raw" / name
        if path.is_file():
            _, info = ReadJson(path)
            result["sources"].append(info)
    return result


def History(paths):
    artifacts = []
    seen = set()
    for input_path in paths:
        path = Path(input_path).resolve(strict=True)
        if path.is_dir() and (path / "memory.json").is_file():
            value = LoadMemory(path)
        elif path.is_file() and ReadJson(path)[0].get("capture_schema_version") == 1:
            value = LoadFrameCapture(path)
        else:
            value = Load(path)
        capture_id = hashlib.sha256(json.dumps(value["sources"], sort_keys=True).encode()).hexdigest()
        if capture_id in seen:
            continue
        seen.add(capture_id)
        metadata = value["metadata"]
        build = metadata.get("build") or {}
        actual_sha = metadata.get("measured_git_sha")
        fingerprint = build.get("executable_sha256")
        build_id = actual_sha + ":" + fingerprint if actual_sha and fingerprint else None
        artifacts.append(dict(capture_id=capture_id, build_id=build_id, source_path=str(path), kind=value["kind"],
                              measured_git_sha=actual_sha, driver=metadata.get("driver"), case=value.get("case"),
                              run_id=value.get("run_id"), snapshot_id=value.get("snapshot_id"),
                              frame_ids=[row.get("engine_frame") for row in value.get("frames", [])], sources=value["sources"]))
    return dict(dashboard_schema_version=1, kind="diagnostic-history-v1", artifacts=artifacts,
                warnings=["只索引显式输入；日期/目录名不是 SHA。未知 build 不合并，capture_id 是内容来源身份，不是 Engine frame ID。"])
