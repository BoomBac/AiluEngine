"""Phase-aligned time-series and multi-cycle memory growth analysis."""

from datetime import datetime
import math
import statistics

from analysis.comparability import AssessComparability, ExtractDimensions, UnwrapValue
from analysis.run_loader import LoadRunBundle, LoadSeriesBundles, ParseRunRef, kMiB


def _ResolveMetricValue(bundle, metric_spec):
    """Resolve a metric value from snapshot metrics or raw engine_stats by full id or suffix."""
    snap = bundle["snapshot"]
    # Direct exact id match
    for m in snap.get("metrics", ()):
        if m["id"] == metric_spec:
            return m["id"], m["unit"], (int(m["value"]) if m.get("value") is not None and m["unit"] in ("bytes", "count") else m.get("value"))
    # Aliases like process.private_commit -> os_process.process.private_commit or os_process.counter_sample.private_commit
    aliases = [metric_spec]
    if metric_spec.startswith("process."):
        suffix = metric_spec[len("process."):]
        aliases.extend([f"os_process.process.{suffix}", f"os_process.counter_sample.{suffix}"])
    elif metric_spec.startswith("heap.") and metric_spec.count(".") == 1:
        suffix = metric_spec[len("heap."):]
        aliases.append(f"heap.primary_heap.{suffix}")

    for cand in aliases:
        for m in snap.get("metrics", ()):
            if m["id"] == cand:
                return m["id"], m["unit"], (int(m["value"]) if m.get("value") is not None and m["unit"] in ("bytes", "count") else m.get("value"))

    # Engine stats paths (e.g. engine_allocator.requested_bytes, dxgi.local_current_usage_bytes, gpu_summary.alive_count)
    stats = bundle.get("engine_stats") or {}
    if metric_spec.startswith("engine_allocator."):
        field = metric_spec.split(".", 1)[1]
        entry = (stats.get("allocator") or {}).get(field)
        if isinstance(entry, dict) and entry.get("available"):
            return metric_spec, ("count" if "count" in field else "bytes"), int(entry["value"])
    if metric_spec.startswith("dxgi."):
        field = metric_spec.split(".", 1)[1]
        dxgi = stats.get("dxgi") or {}
        if dxgi.get("available") and dxgi.get(field) is not None:
            return metric_spec, "bytes", int(dxgi[field])
    if metric_spec.startswith("gpu_summary."):
        field = metric_spec.split(".", 1)[1]
        gs = stats.get("gpu_summary") or {}
        if gs.get("available") and gs.get(field) is not None:
            return metric_spec, "count", int(gs[field])
    return metric_spec, "bytes", None


def _ParseIsoSeconds(ts):
    if not isinstance(ts, str):
        return None
    try:
        return datetime.fromisoformat(ts.replace("Z", "+00:00")).timestamp()
    except ValueError:
        return None


def _LinearRegression(xs, ys):
    n = len(xs)
    mean_x = sum(xs) / n
    mean_y = sum(ys) / n
    sxx = sum((x - mean_x) ** 2 for x in xs)
    syy = sum((y - mean_y) ** 2 for y in ys)
    sxy = sum((x - mean_x) * (y - mean_y) for x, y in zip(xs, ys))
    if sxx == 0:
        return 0.0, mean_y, 0.0
    slope = sxy / sxx
    intercept = mean_y - slope * mean_x
    if syy == 0:
        r2 = 1.0 if slope == 0 else 0.0
    else:
        ss_res = sum((y - (slope * x + intercept)) ** 2 for x, y in zip(xs, ys))
        r2 = max(0.0, 1.0 - ss_res / syy)
    return slope, intercept, r2


def _ExtractProcessSamplesSeries(bundle, metric_spec, phase):
    samples = bundle.get("process_samples")
    if not isinstance(samples, list) or len(samples) < 2:
        return None
    if not (metric_spec.startswith("process.") or metric_spec.startswith("os_process.")):
        return None
    field = metric_spec.split(".")[-1]
    bundle_phase = ExtractDimensions(bundle)["phase"]
    if phase is not None and bundle_phase != phase:
        return []
    points = []
    for idx, sample in enumerate(samples):
        val_str = (sample.get("bytes") or {}).get(field)
        ts_str = sample.get("sample_utc")
        points.append({
            "index": idx,
            "run_id": bundle["run_id"],
            "snapshot_id": f"{bundle['snapshot_id']}#sample_{idx}",
            "phase": bundle_phase,
            "timestamp_utc": ts_str,
            "timestamp_sec": _ParseIsoSeconds(ts_str),
            "metric_id": f"os_process.counter_sample.{field}",
            "value": int(val_str) if val_str is not None else None,
            "retiring_count": 0,
            "fence_pending": False,
        })
    return points


def _HasReleaseLagSignals(bundle):
    stats = bundle.get("engine_stats") or {}
    gs = stats.get("gpu_summary") or {}
    retiring = int(gs.get("retiring_count") or 0)
    fence_pending = any(bool(p.get("fence_pending")) or int(p.get("pending_fence_count") or 0) > 0 for p in (stats.get("pools") or ()))
    return retiring > 0 or fence_pending, retiring


def AnalyzeGrowth(run_refs, metric="os_process.process.private_commit", phase=None):
    """Estimate trend, warmup plateau, noise, release lag, and outliers without dropping data."""
    if isinstance(run_refs, (str,)) or not isinstance(run_refs, (list, tuple)):
        run_refs = [run_refs]

    # Single-run counter time series fallback when raw/process.json has multiple samples.
    single_series = None
    if len(run_refs) == 1:
        rdir, sid = ParseRunRef(run_refs[0])
        if sid is None and (rdir / "memory.json").is_file() and not (rdir / "snapshots").is_dir():
            sole = LoadRunBundle(run_refs[0])
            single_series = _ExtractProcessSamplesSeries(sole, metric, phase)
            bundles = [sole]
        else:
            bundles = LoadSeriesBundles(run_refs)
    else:
        bundles = LoadSeriesBundles(run_refs)

    series_mode = "single_run_counter_samples" if single_series is not None else "multi_snapshot_series"
    points = []
    incomparable_reasons = []
    resolved_metric_ids = set()
    resolved_units = set()

    if single_series is not None:
        points = single_series
        for pt in points:
            resolved_metric_ids.add(pt["metric_id"])
            resolved_units.add("bytes")
    else:
        filtered = []
        for b in bundles:
            b_phase = ExtractDimensions(b)["phase"]
            if phase is not None and b_phase != phase:
                continue
            filtered.append((b, b_phase))
        if len(filtered) >= 2:
            anchor = filtered[0][0]
            for other, _ in filtered[1:]:
                comp = AssessComparability(anchor, other, mode="standard", allow_change=("phase", "label", "git_sha"))
                if comp["status"] == "incomparable":
                    reasons = [m["reason"] for m in comp["mismatches"] if m["severity"] == "blocking"]
                    incomparable_reasons.extend(reasons)
        for idx, (b, b_phase) in enumerate(filtered):
            mid, unit, val = _ResolveMetricValue(b, metric)
            resolved_metric_ids.add(mid)
            resolved_units.add(unit)
            ts = b["snapshot"].get("collection", {}).get("end_utc")
            ts_str = ts if isinstance(ts, str) else None
            has_lag, retiring = _HasReleaseLagSignals(b)
            points.append({
                "index": idx,
                "run_id": b["run_id"],
                "snapshot_id": b["snapshot_id"],
                "phase": b_phase,
                "timestamp_utc": ts_str,
                "timestamp_sec": _ParseIsoSeconds(ts_str),
                "metric_id": mid,
                "value": val,
                "retiring_count": retiring,
                "fence_pending": has_lag,
            })
        # Check same vs repeated run identity
        pids = {(b["snapshot"]["process"]["pid"], UnwrapValue(b["snapshot"]["process"].get("creation_time_utc"))) for b, _ in filtered}
        if len(filtered) > 1 and len(pids) == 1:
            series_mode = "single_run_snapshots"
        elif len(filtered) > 1:
            series_mode = "repeated_runs"

    valid_points = [p for p in points if p["value"] is not None]
    unit = next(iter(resolved_units)) if len(resolved_units) == 1 else "mixed"

    if len(resolved_metric_ids) > 1:
        incomparable_reasons.append(f"Mixed metric definitions resolved across series: {sorted(resolved_metric_ids)}")
    if unit == "mixed":
        incomparable_reasons.append("Mixed metric units across series")

    base_doc = {
        "schema_version": 1,
        "metric": metric,
        "resolved_metric_ids": sorted(resolved_metric_ids),
        "unit": unit,
        "phase_filter": phase,
        "series_mode": series_mode,
        "total_points": len(points),
        "valid_points": len(valid_points),
        "incomparable_reasons": sorted(set(incomparable_reasons)),
        "points": [{k: (str(v) if k == "value" and v is not None else v) for k, v in p.items()} for p in points],
    }

    if incomparable_reasons or len(valid_points) < 3:
        reason = "; ".join(sorted(set(incomparable_reasons))) if incomparable_reasons else f"Need at least 3 comparable valid points (got {len(valid_points)})"
        return {
            **base_doc,
            "classification": "insufficient_evidence",
            "reason": reason,
            "summary": None,
            "outliers": [],
        }

    ys = [float(p["value"]) for p in valid_points]
    xs = [float(i) for i in range(len(valid_points))]
    slope_step, intercept, r2 = _LinearRegression(xs, ys)
    ts_vals = [p["timestamp_sec"] for p in valid_points]
    slope_sec = None
    duration_sec = None
    if all(t is not None for t in ts_vals) and ts_vals[-1] > ts_vals[0]:
        t0 = ts_vals[0]
        tx = [t - t0 for t in ts_vals]
        slope_sec, _, _ = _LinearRegression(tx, ys)
        duration_sec = round(ts_vals[-1] - ts_vals[0], 3)

    start_val = int(valid_points[0]["value"])
    end_val = int(valid_points[-1]["value"])
    min_val = int(min(ys))
    max_val = int(max(ys))
    net_delta = end_val - start_val
    mean_val = statistics.mean(ys)
    stddev_val = statistics.stdev(ys) if len(ys) >= 2 else 0.0
    med = statistics.median(ys)
    abs_devs = [abs(y - med) for y in ys]
    mad = statistics.median(abs_devs)

    # Flag outliers via residual / MAD WITHOUT dropping them from regression.
    residuals = [y - (slope_step * x + intercept) for x, y in zip(xs, ys)]
    res_med = statistics.median([abs(r) for r in residuals])
    outlier_scale = max(res_med * 1.4826, 1.0)
    outliers = []
    for p, res in zip(valid_points, residuals):
        if res_med > 0 and abs(res) > 3.5 * outlier_scale:
            outliers.append({
                "index": p["index"],
                "snapshot_id": p["snapshot_id"],
                "value": str(p["value"]),
                "residual_bytes": str(int(round(res))),
            })

    # Half-split trend check for warmup plateau vs sustained growth vs release lag.
    mid = max(2, len(valid_points) // 2)
    first_half_slope, _, _ = _LinearRegression(xs[:mid], ys[:mid])
    tail_xs = xs[mid - 1:]
    tail_ys = ys[mid - 1:]
    tail_slope, _, _ = _LinearRegression(tail_xs, tail_ys) if len(tail_xs) >= 2 else (0.0, 0.0, 0.0)
    tail_span = max(tail_ys) - min(tail_ys)
    total_span = max(max_val - min_val, 1)

    # Data-driven noise check (step size vs residual noise floor).
    rms_res = math.sqrt(sum(r * r for r in residuals) / len(residuals))
    signal_to_noise = abs(slope_step * (len(ys) - 1)) / max(rms_res, 1.0)

    any_retiring_lag = any(p["fence_pending"] for p in valid_points)
    peak_idx = max(range(len(ys)), key=lambda i: ys[i])
    peak_receded = peak_idx < len(ys) - 1 and (max_val - end_val) >= 0.5 * (max_val - start_val) and max_val > start_val
    elevated_points = sum(1 for y in ys if (y - min_val) >= 0.35 * total_span)

    if total_span == 0 or (abs(net_delta) <= rms_res and total_span <= max(mean_val * 0.005, 1.0)):
        classification = "stable"
        reason = "Values remained flat within measurement precision across the window."
    elif peak_receded and (any_retiring_lag or (elevated_points >= 2 and abs(net_delta) <= 0.35 * total_span)):
        classification = "release_lag"
        reason = "Metric spiked and receded toward baseline within the window" + (" (with retiring/pending fence signals)." if any_retiring_lag else ".")
    elif (
        net_delta > 0
        and first_half_slope > 0
        and abs(tail_slope) <= 0.25 * first_half_slope
        and tail_span <= 0.25 * total_span
    ):
        classification = "warmup_plateau"
        reason = "Initial ramp stabilized into a flat tail plateau (tail span <= 25% of total span)."
    elif slope_step > 0 and net_delta > 0 and r2 >= 0.65 and signal_to_noise >= 2.0 and tail_slope > 0:
        classification = "linear_growth"
        reason = f"Sustained positive trend across {len(valid_points)} points (R^2={r2:.3f}, SNR={signal_to_noise:.2f})."
    elif r2 < 0.45 and signal_to_noise < 2.0:
        classification = "noise_oscillation"
        reason = f"Fluctuations without statistically consistent trend (R^2={r2:.3f}, SNR={signal_to_noise:.2f})."
    elif slope_step > 0 and net_delta > 0 and r2 >= 0.5 and tail_slope > 0:
        classification = "linear_growth"
        reason = f"Positive upward drift across {len(valid_points)} points (R^2={r2:.3f}, SNR={signal_to_noise:.2f})."
    else:
        classification = "noise_oscillation"
        reason = f"Non-monotonic or weak trend (R^2={r2:.3f}, net_delta={net_delta})."

    return {
        **base_doc,
        "classification": classification,
        "reason": reason,
        "summary": {
            "window": {
                "start_utc": valid_points[0]["timestamp_utc"],
                "end_utc": valid_points[-1]["timestamp_utc"],
                "duration_sec": duration_sec,
                "steps": len(valid_points),
            },
            "start_value": str(start_val),
            "end_value": str(end_val),
            "min_value": str(min_val),
            "max_value": str(max_val),
            "net_delta": str(net_delta),
            "mean": round(mean_val, 3),
            "stddev": round(stddev_val, 3),
            "mad": round(mad, 3),
            "rms_residual": round(rms_res, 3),
            "slope_per_step": round(slope_step, 3),
            "slope_per_sec": round(slope_sec, 3) if slope_sec is not None else None,
            "r_squared": round(r2, 4),
            "signal_to_noise": round(signal_to_noise, 3),
            "first_half_slope": round(first_half_slope, 3),
            "tail_slope": round(tail_slope, 3),
        },
        "outliers": outliers,
        "outliers_retained_in_regression": True,
    }


def FormatGrowthMarkdown(growth_doc):
    """Render deterministic Markdown report for growth/trend analysis."""
    lines = [
        f"# Growth Analysis (`{growth_doc['metric']}`)",
        "",
        f"- Classification: **{growth_doc['classification']}** — {growth_doc['reason']}",
        f"- Series mode: `{growth_doc['series_mode']}` | Phase filter: `{growth_doc['phase_filter'] or 'none'}` | Valid points: {growth_doc['valid_points']}/{growth_doc['total_points']}",
    ]
    if growth_doc["incomparable_reasons"]:
        lines.append(f"- Incomparability warnings: {'; '.join(growth_doc['incomparable_reasons'])}")
    if summary := growth_doc.get("summary"):
        unit = growth_doc["unit"]
        def _Val(v):
            return f"{int(v) / kMiB:.3f} MiB ({v} B)" if unit == "bytes" else str(v)
        slope_str = f"{summary['slope_per_step'] / kMiB:+.4f} MiB/step ({summary['slope_per_step']:+.1f} B/step)" if unit == "bytes" else f"{summary['slope_per_step']:+.3f}/step"
        lines.extend([
            f"- Start -> End: {_Val(summary['start_value'])} -> {_Val(summary['end_value'])} (net {int(summary['net_delta']):+d} {unit})",
            f"- Range: min {_Val(summary['min_value'])}, max {_Val(summary['max_value'])}, stddev {summary['stddev']:.1f}, R^2={summary['r_squared']:.4f}",
            f"- Slope: {slope_str}" + (f", {summary['slope_per_sec']:+.1f} {unit}/s" if summary["slope_per_sec"] is not None else ""),
        ])
    if growth_doc.get("outliers"):
        lines.append(f"- Outliers detected (retained in regression): {len(growth_doc['outliers'])}")
    lines.extend(["", "| # | Snapshot | Phase | Value |", "|---:|---|---|---:|"])
    for p in growth_doc["points"]:
        val = p["value"]
        vdisp = (f"{int(val) / kMiB:.3f} MiB" if growth_doc["unit"] == "bytes" else str(val)) if val is not None else "unavailable"
        lines.append(f"| {p['index']} | `{p['snapshot_id']}` | `{p['phase'] or '–'}` | {vdisp} |")
    lines.append("")
    return "\n".join(lines)
