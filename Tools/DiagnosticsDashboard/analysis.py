"""M1：保守复用现有 Benchmark oracle，并保留 CPU self/inclusive 语义。"""
import importlib.util
from pathlib import Path
from adapters import AdapterError, LoadProfile, Metadata, Number, ReadJson


def BenchmarkOracle():
    path = Path(__file__).resolve().parents[2] / "Test/CompareBenchmark.py"
    spec = importlib.util.spec_from_file_location("s7_existing_benchmark_oracle", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def FreezeBenchmark(paths, output):
    return BenchmarkOracle().Freeze(paths, output)


def CompareBenchmark(baseline, paths, metrics=None, budgets=None):
    # 所有原判定、重复数、raw integrity、阈值、噪声区间和退出结果均保留。
    result = BenchmarkOracle().Compare(baseline, paths, metrics=metrics, budgets=budgets)
    sources, measured = [], []
    for path in [Path(baseline)] + [Path(directory) / "run.json" for directory in paths]:
        try:
            value, source = ReadJson(path)
            sources.append(source)
            if path.name == "run.json":
                measured.append(dict(run_path=str(path.resolve()), **Metadata(value)))
        except (OSError, ValueError):
            sources.append(dict(path=str(path.resolve()), availability="unavailable"))
    return dict(dashboard_schema_version=1, kind="benchmark-comparison-v1", oracle="Test/CompareBenchmark.py", sources=sources,
                candidate_measurements=measured, result=result, limitations=["Debug 只作诊断；优化收益需正式 Release 相同 case 三轮和正确性验收。",
                                           "没有连续物理主机 ID 的旧数据只具有原 oracle 的环境身份保证。"])


def ProfileAnalysis(path, view="self", query="", module=None, minimum_samples=0, minimum_share=0):
    if view not in ("self", "inclusive", "file"):
        raise AdapterError("热点 view 必须为 self/inclusive/file")
    Number(minimum_samples, "minimum_samples", True)
    Number(minimum_share, "minimum_share")
    if minimum_share > 1:
        raise AdapterError("minimum_share 必须在 0..1")
    profile = LoadProfile(path)
    key = {"self": "self_by_function", "inclusive": "inclusive_by_function", "file": "self_by_file_line"}[view]
    rows = profile.get(key)
    if rows is None:
        return dict(profile=profile, analysis=dict(availability="unavailable", reason="输入没有 " + key))
    needle = query.casefold()
    selected = [row for row in rows if row["samples"] >= minimum_samples and row["share"] >= minimum_share
                and (not module or row.get("module") == module)
                and (not needle or needle in str(row.get("name", "")).casefold() or needle in str(row.get("location", "")).casefold())]
    selected.sort(key=lambda row: (-row["samples"], str(row.get("name", ""))))
    interval = profile["capture"]["sample_interval_ms"]
    target_samples = profile["capture"]["target_samples"]
    analyzed = []
    for row in selected:
        analyzed.append(dict(row, sampled_cpu_estimate_ms=row["samples"] * interval,
                             source_unit="samples", unit="ms estimated CPU computation",
                             share_denominator="all target process samples", denominator_samples=target_samples))
    symbol_sources = profile.get("symbol_sources") or {}
    unresolved = symbol_sources.get("unresolved")
    return dict(profile=profile, analysis=dict(availability="available", view=view, rows=analyzed,
                filters=dict(query=query, module=module, minimum_samples=minimum_samples, minimum_share=minimum_share),
                unresolved_samples=unresolved, unresolved_fraction=unresolved / target_samples if unresolved is not None and target_samples else None,
                semantics="Self CPU 排除 callees" if view != "inclusive" else "Inclusive CPU 包含 callees；不可相加作为 frame wall",
                chains=profile.get("chains"), call_tree_availability="unavailable",
                call_tree_reason="legacy 只输出 Top 聚合与 chain，不包含完整 caller/callee tree；保留原链，不重构不存在的树",
                thread_filter_availability="unavailable", thread_filter_reason="热点行只保留线程集合，无逐线程热点采样分布",
                observed_threads=profile.get("threads"), timeline_100ms=profile.get("timeline_100ms")))
