"""Schema-v1 immutable baseline snapshots and conservative repeated-run comparisons."""
import argparse
import csv
import hashlib
import io
import json
import math
import statistics
from datetime import datetime, timezone
from pathlib import Path


class IncomparableError(ValueError):
    pass


def Read(path):
    return json.loads(Path(path).read_text(encoding="utf-8-sig"))


def Digest(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True, separators=(",", ":"), allow_nan=False).encode()).hexdigest()


def Quantile(values, probability):
    ordered = sorted(values)
    position = (len(ordered) - 1) * probability
    low = int(position)
    return ordered[low] + (ordered[min(low + 1, len(ordered) - 1)] - ordered[low]) * (position - low)


def Identity(run):
    hardware = run["hardware"]
    environment = hardware["environment"]
    case = run["case"]
    build = run["build"]
    luid = hardware.get("gpu_luid")
    gpu = None
    if luid:
        adapter = next((v for v in environment.get("Adapters", []) if int(v["AdapterLuid"]) == int(luid, 16)), None)
        if adapter is None: raise ValueError("Missing selected adapter identity")
        driver = next((v for v in environment["GPU"] if v["Name"] == adapter["Description"]), None)
        if not driver: raise ValueError("Missing selected driver identity")
        gpu = dict(luid=str(luid).lower(), name=driver["Name"], driver=driver["DriverVersion"])
    if not environment.get("CPU", {}).get("Name") or not environment.get("OS", {}).get("Version"):
        raise ValueError("Missing CPU/OS identity")
    workload = {k: v for k, v in run["workload"].items() if k != "inputs"}
    collection = dict(run["collection"])
    if isinstance(collection.get("render_cpu_runtime"), dict):
        # The per-repeat evidence path is provenance, while its measured runtime settings remain control variables.
        collection["render_cpu_runtime"] = {k: v for k, v in collection["render_cpu_runtime"].items() if k != "source"}
    return dict(schema=run["schema_version"], case={k: case.get(k) for k in ("id", "version", "adapter", "native_case")},
                workload=workload, cpu=environment["CPU"], os=environment["OS"]["Version"], gpu=gpu,
                power_plan=environment.get("PowerPlan"),
                build={k: build.get(k) for k in ("configuration", "compiler", "sdk", "flags", "optimization", "cpu_target_optimization")},
                collection=collection, statistics=run["statistics_enabled"],
                image_policy=run.get("golden_comparison_policy", {"mode": "exact"}))


def ValidateSnapshot(snapshot):
    run, summary, validation, frames = (snapshot[k] for k in ("run", "summary", "validation", "frames"))
    if run.get("schema_version") != 1 or any(v.get("status") != "PASS" for v in (summary, validation, run["launch"])):
        raise ValueError("Correctness/launch/validation did not pass")
    if summary.get("schema_version") != 1 or (summary.get("golden_comparison") or {}).get("passed") is False:
        raise ValueError("Summary schema/golden comparison failed")
    if run["launch"].get("exit_code") != 0 or run["launch"].get("timed_out", False):
        raise ValueError("Native exit/timeout failed")
    if not run.get("statistics_enabled") or summary.get("invalid_count", 0) or validation.get("invalid_count", 0):
        raise ValueError("Invalid or statistics-off data")
    warmup, samples = run["warmup_frames"], run["sample_frames"]
    if len(frames) != warmup + samples or summary.get("sample_count") != samples:
        raise ValueError("Missing/extra frames")
    previous = {}
    for index, frame in enumerate(frames):
        if frame["valid"].lower() not in ("true", "1") or frame["stage"] != ("warmup" if index < warmup else "sample"):
            raise ValueError("Invalid frame/stage")
        if run["case"].get("adapter") != "cpu" and not frame.get("gpu_frame_id"):
            raise ValueError("Missing GPU frame identity")
        for key in ("source_frame_id", "gpu_frame_id"):
            raw = frame.get(key, "")
            if not raw and key == "gpu_frame_id": continue
            if not raw.isdecimal() or int(raw) >= 2**64: raise ValueError("Invalid integer frame identity")
            value = int(raw)
            if key in previous and value != previous[key] + 1: raise ValueError("Nonconsecutive frame identity")
            previous[key] = value
        if frame.get("gpu_frame_id"):
            submitted, completed = frame.get("submitted_fence"), frame.get("completed_fence")
            # M1 BenchmarkData maps native submitted Fence to submit_id. E2E submit_id is an ordinal, so never use it there.
            if not submitted and run["case"].get("adapter") in ("rhi", "editor"):
                submitted = frame.get("submit_id")
            if not submitted or not completed or not submitted.isdecimal() or not completed.isdecimal():
                raise ValueError("Missing/noninteger GPU fence")
            if not submitted or not completed or not (0 < int(submitted) <= int(completed) < 2**64 - 1):
                raise ValueError("Unfinished/invalid GPU fence")
            if frame.get("query_completed", "").lower() in ("false", "0"): raise ValueError("Unfinished query")
    available = {}
    for name, metric in summary["metrics"].items():
        if metric["availability"] != "available": continue
        all_values = [float(row[name]) for row in frames]
        values = all_values[warmup:]
        if len(values) != samples or not all(math.isfinite(v) and v >= 0 for v in all_values):
            raise ValueError("Nonfinite/negative metric: " + name)
        expected = dict(mean=statistics.mean(values), min=min(values), max=max(values),
                        p50=Quantile(values, .5), p95=Quantile(values, .95), p99=Quantile(values, .99))
        if metric["count"] != samples or any(metric.get(k, 0) for k in ("invalid_count", "missing_count")):
            raise ValueError("Metric sample count differs: " + name)
        if any(not math.isclose(metric[k], v, rel_tol=1e-9, abs_tol=1e-10) for k, v in expected.items()):
            raise ValueError("Summary differs from raw distribution: " + name)
        available[name] = dict(unit=metric["unit"], scope=metric["scope"], source=metric["source"])
    if not available: raise ValueError("No measured metric")
    return Identity(run), available


def LoadCohort(paths):
    if len(paths) < 3 or len(set(str(Path(p).resolve()) for p in paths)) != len(paths):
        raise ValueError("At least three distinct repeats required")
    snapshots = []
    for path in paths:
        directory = Path(path).resolve()
        names = ("run.json", "summary.json", "validation.json", "frames.csv")
        blobs = {name: (directory / name).read_bytes() for name in names}
        snapshot = dict(directory=str(directory), run=Read(directory / "run.json"), summary=Read(directory / "summary.json"),
                        validation=Read(directory / "validation.json"),
                        frames=list(csv.DictReader(io.StringIO(blobs["frames.csv"].decode("utf-8-sig")))),
                        evidence_sha256={name: hashlib.sha256(data).hexdigest() for name, data in blobs.items()})
        ValidateSnapshot(snapshot)
        snapshots.append(snapshot)
    identities = [ValidateSnapshot(s) for s in snapshots]
    if any(item != identities[0] for item in identities): raise IncomparableError("Incompatible repeats within cohort")
    pids = [s["run"]["launch"].get("pid") for s in snapshots]
    if any(v is None for v in pids) or len(set(pids)) != len(pids): raise ValueError("Independent process evidence missing")
    binaries = [{k: s["run"]["build"].get(k) for k in ("executable_sha256", "engine_sha256")} for s in snapshots]
    if any(item != binaries[0] for item in binaries): raise IncomparableError("Binary changed within repeated cohort")
    return dict(identity=identities[0][0], metric_definitions=identities[0][1], repeats=snapshots)


def ExclusiveJson(path, value):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("x", encoding="utf-8") as stream:
        json.dump(value, stream, indent=2, ensure_ascii=False, allow_nan=False)
        stream.write("\n")


def Freeze(paths, output):
    payload = LoadCohort(paths)
    payload["frozen_utc"] = datetime.now(timezone.utc).isoformat()
    result = dict(baseline_version=1, baseline_id=Digest(payload), payload=payload,
                  limits=["Recorded hardware identity only; legacy data may lack a stable physical host ID",
                          "Immutable observation, not a product budget or zeroed historical RHI debt"])
    ExclusiveJson(output, result)
    return result


def LoadBaseline(path):
    baseline = Read(path)
    if baseline.get("baseline_version") != 1 or Digest(baseline["payload"]) != baseline["baseline_id"]:
        raise ValueError("Corrupt baseline digest/version")
    cohort = baseline["payload"]
    if len(cohort["repeats"]) < 3: raise ValueError("Incomplete frozen baseline")
    for snapshot in cohort["repeats"]:
        identity, definitions = ValidateSnapshot(snapshot)
        if identity != cohort["identity"] or definitions != cohort["metric_definitions"]:
            raise ValueError("Frozen baseline identity changed")
    return baseline


def Distribution(values):
    return dict(runs=values, median=statistics.median(values), min=min(values), max=max(values),
                range=max(values) - min(values), stdev=statistics.stdev(values))


def Compare(baseline_path, paths, metrics=None, budgets=None):
    try:
        baseline = LoadBaseline(baseline_path)
        candidate = LoadCohort(paths)
    except IncomparableError as error:
        return dict(status="INCOMPARABLE", reasons=[str(error)], metrics={})
    except (ValueError, KeyError, OSError, TypeError, csv.Error) as error:
        return dict(status="INVALID", reasons=[str(error)], metrics={})
    previous = baseline["payload"]
    if previous["identity"] != candidate["identity"] or previous["metric_definitions"] != candidate["metric_definitions"]:
        return dict(status="INCOMPARABLE", reasons=["Case/workload/hardware/driver/build/mode/metric definition differs"], metrics={})
    selected = metrics or [name for name, definition in candidate["metric_definitions"].items() if definition["unit"] == "ms"]
    if not selected or not isinstance(budgets or {}, dict):
        return dict(status="INVALID", reasons=["No timing metric or invalid budget mapping"], metrics={})
    if any(not isinstance(v, (int, float)) or not math.isfinite(v) or v < 0 for v in (budgets or {}).values()):
        return dict(status="INVALID", reasons=["Invalid budget"], metrics={})
    comparisons = {}
    for name in selected:
        if name not in candidate["metric_definitions"]:
            return dict(status="INVALID", reasons=["Requested metric unavailable: " + name], metrics={})
        comparisons[name] = {}
        for quantile, percent in (("p50", 5), ("p95", 10), ("p99", 10)):
            old = Distribution([s["summary"]["metrics"][name][quantile] for s in previous["repeats"]])
            new = Distribution([s["summary"]["metrics"][name][quantile] for s in candidate["repeats"]])
            delta = new["median"] - old["median"]
            noise = max(old["range"], new["range"])
            overlap = max(old["min"], new["min"]) <= min(old["max"], new["max"])
            threshold = abs(old["median"]) * percent / 100
            clear = not overlap and abs(delta) > noise and abs(delta) > max(threshold, 1e-12)
            status = ("REGRESSION" if delta > 0 else "IMPROVEMENT") if clear else "NO_CLEAR_CHANGE"
            budget = (budgets or {}).get(name)
            comparisons[name][quantile] = dict(status=status, baseline=old, candidate=new, delta=delta,
                delta_ms=delta if candidate["metric_definitions"][name]["unit"] == "ms" else None,
                delta_percent=100 * delta / old["median"] if old["median"] else None, noise_range=noise,
                advisory_percent=percent, intervals_overlap=overlap, budget=budget if budget is not None else "TBD",
                budget_gap=budget - new["median"] if budget is not None else None,
                reason="Separated intervals and delta exceeds observed noise/advisory" if clear else "Noise/interval/advisory prevents a clear claim")
    states = [v["status"] for metric in comparisons.values() for v in metric.values()]
    status = "REGRESSION" if "REGRESSION" in states else "IMPROVEMENT" if "IMPROVEMENT" in states else "NO_CLEAR_CHANGE"
    return dict(status=status, baseline_id=baseline["baseline_id"], identity=candidate["identity"], metrics=comparisons,
                reasons=["Any individual regression wins; repeats are never pooled or averaged to hide it"],
                followup="Use A/B/A alternation for any detected regression; timing deltas alone do not prove a critical-path bottleneck")


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    freeze = commands.add_parser("freeze")
    freeze.add_argument("--runs", nargs="+", required=True)
    freeze.add_argument("--output", required=True)
    imported = commands.add_parser("import")
    imported.add_argument("baseline")
    imported.add_argument("--output", required=True)
    compare = commands.add_parser("compare")
    compare.add_argument("baseline")
    compare.add_argument("--runs", nargs="+", required=True)
    compare.add_argument("--metric", action="append")
    compare.add_argument("--budgets")
    compare.add_argument("--output", required=True)
    args = parser.parse_args()
    if args.command == "freeze":
        result = Freeze(args.runs, args.output)
        print(json.dumps(dict(status="FROZEN", baseline_id=result["baseline_id"])))
        return 0
    if args.command == "import":
        result = LoadBaseline(args.baseline)
        ExclusiveJson(args.output, result)
        print(json.dumps(dict(status="IMPORTED", baseline_id=result["baseline_id"])))
        return 0
    result = Compare(args.baseline, args.runs, args.metric, Read(args.budgets) if args.budgets else None)
    ExclusiveJson(args.output, result)
    print(json.dumps(dict(status=result["status"], output=args.output)))
    return 1 if result["status"] == "REGRESSION" else 2 if result["status"] in ("INVALID", "INCOMPARABLE") else 0


if __name__ == "__main__":
    raise SystemExit(Main())
