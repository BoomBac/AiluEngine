"""Immutable regression baseline store and comparability-gated regression evaluator (T6.3)."""

from datetime import datetime, timezone
import json
from pathlib import Path
import re
import statistics

from analysis.comparability import AssessComparability, ExtractDimensions


def _SafeName(text):
    return re.sub(r"[^A-Za-z0-9._-]+", "_", str(text or "unknown")).strip("_")


def CreateBaselineRecord(
    case_id,
    case_version,
    run_bundles,
    thresholds=None,
    notes=None,
):
    """Build an immutable baseline record from >= 1 comparable run bundles."""
    if not run_bundles:
        raise ValueError("Cannot create baseline from empty run list")
    anchor = run_bundles[0]
    for other in run_bundles[1:]:
        comp = AssessComparability(anchor, other, mode="standard")
        if comp["status"] == "incomparable":
            raise ValueError(f"Cannot build baseline from incomparable repeats: {comp['mismatches']}")

    dim = ExtractDimensions(anchor)
    metrics_agg = {}
    metric_units = {}
    values_by_id = {}
    for b in run_bundles:
        for m in b["snapshot"].get("metrics", ()):
            if m.get("value") is None or m["unit"] not in ("bytes", "count", "seconds"):
                continue
            val = int(m["value"]) if m["unit"] in ("bytes", "count") else float(m["value"])
            values_by_id.setdefault(m["id"], []).append(val)
            metric_units[m["id"]] = m["unit"]

    for mid, vals in sorted(values_by_id.items()):
        med = statistics.median(vals)
        unit = metric_units[mid]
        if unit in ("bytes", "count"):
            med_out = str(int(round(med)))
            min_out = str(min(vals))
            max_out = str(max(vals))
        else:
            med_out = round(float(med), 6)
            min_out = min(vals)
            max_out = max(vals)
        metrics_agg[mid] = {
            "unit": unit,
            "count": len(vals),
            "median": med_out,
            "min": min_out,
            "max": max_out,
        }

    return {
        "schema_version": 1,
        "immutable": True,
        "created_utc": datetime.now(timezone.utc).isoformat(),
        "case_id": case_id,
        "case_version": str(case_version),
        "legacy": dim["legacy_identity"],
        "dimensions": dim,
        "repeat_count": len(run_bundles),
        "artifact_refs": [
            {
                "run_id": b["run_id"],
                "snapshot_id": b["snapshot_id"],
                "path": str(b["snapshot_dir"]),
            }
            for b in run_bundles
        ],
        "thresholds": thresholds or {
            "os_process.process.private_commit": {"abs_bytes": str(32 * 1024 * 1024), "rel_pct": 10.0},
            "os_process.process.working_set": {"abs_bytes": str(32 * 1024 * 1024), "rel_pct": 10.0},
            "os_process.counter_sample.private_commit": {"abs_bytes": str(32 * 1024 * 1024), "rel_pct": 10.0},
            "os_process.counter_sample.working_set": {"abs_bytes": str(32 * 1024 * 1024), "rel_pct": 10.0},
        },
        "metrics": metrics_agg,
        "notes": notes or "",
        "anchor_manifest": anchor["manifest"],
        "anchor_snapshot": anchor["snapshot"],
    }


def SaveBaseline(store_dir, record):
    """Write baseline JSON immutably; refuses to overwrite any existing baseline file."""
    store = Path(store_dir) / _SafeName(record["case_id"])
    store.mkdir(parents=True, exist_ok=True)
    sha = (record["dimensions"].get("git_sha") or "nogit")[:12]
    cfg = record["dimensions"].get("build_configuration") or "unknown"
    stamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    path = store / f"{stamp}_{_SafeName(cfg)}_{_SafeName(sha)}.json"
    if path.exists():
        raise FileExistsError(f"Refusing to overwrite immutable baseline: {path}")
    path.write_text(json.dumps(record, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return path


def LoadLatestBaseline(store_dir, case_id, build_configuration=None):
    store = Path(store_dir) / _SafeName(case_id)
    if not store.is_dir():
        return None, None
    cands = sorted(store.glob("*.json"), reverse=True)
    for path in cands:
        doc = json.loads(path.read_text(encoding="utf-8-sig"))
        if build_configuration and doc.get("dimensions", {}).get("build_configuration") != build_configuration:
            continue
        return doc, path
    return None, None


def EvaluateRegression(baseline_record, current_bundles, mode="build_regression", allow_change=()):
    """Compare current run repeats against an immutable baseline with comparability gating."""
    if not baseline_record:
        return {"status": "insufficient_data", "reason": "No immutable baseline available for case", "metrics": []}
    if not current_bundles:
        return {"status": "insufficient_data", "reason": "No current runs supplied", "metrics": []}

    anchor_cur = current_bundles[0]
    baseline_pseudo_bundle = {
        "run_dir": Path("."),
        "snapshot_dir": Path("."),
        "run_id": baseline_record["anchor_snapshot"]["run_id"],
        "snapshot_id": baseline_record["anchor_snapshot"]["snapshot_id"],
        "manifest": baseline_record["anchor_manifest"],
        "snapshot": baseline_record["anchor_snapshot"],
    }
    comp = AssessComparability(baseline_pseudo_bundle, anchor_cur, mode=mode, allow_change=allow_change)
    if comp["status"] == "incomparable":
        return {
            "status": "incomparable",
            "reason": "Baseline and current run failed comparability gate",
            "comparability": comp,
            "metrics": [],
        }

    thresholds = baseline_record.get("thresholds") or {}
    base_metrics = baseline_record.get("metrics") or {}
    cur_values = {}
    for b in current_bundles:
        for m in b["snapshot"].get("metrics", ()):
            if m.get("value") is not None and m["unit"] in ("bytes", "count"):
                cur_values.setdefault(m["id"], []).append(int(m["value"]))

    eval_rows = []
    any_regressed = False
    any_improved = False
    for mid, thresh in sorted(thresholds.items()):
        bm = base_metrics.get(mid)
        vals = cur_values.get(mid)
        if not bm or not vals:
            continue
        base_med = int(bm["median"])
        cur_med = int(round(statistics.median(vals)))
        cur_spread = max(vals) - min(vals)
        delta = cur_med - base_med
        abs_lim = int(thresh["abs_bytes"])
        rel_lim = base_med * float(thresh["rel_pct"]) / 100.0
        effective_lim = max(abs_lim, rel_lim, float(cur_spread))

        if delta > effective_lim:
            verdict = "regressed"
            any_regressed = True
        elif delta < -max(abs_lim, rel_lim):
            verdict = "improved"
            any_improved = True
        else:
            verdict = "stable"

        eval_rows.append({
            "metric_id": mid,
            "baseline_median_bytes": str(base_med),
            "current_median_bytes": str(cur_med),
            "current_repeat_spread_bytes": str(cur_spread),
            "delta_bytes": str(delta),
            "effective_threshold_bytes": str(int(round(effective_lim))),
            "verdict": verdict,
        })

    if not eval_rows:
        return {"status": "insufficient_data", "reason": "No overlapping thresholded metrics available", "comparability": comp, "metrics": []}
    overall = "regressed" if any_regressed else ("improved" if any_improved else "stable")
    return {
        "status": overall,
        "comparability": comp,
        "repeat_count": len(current_bundles),
        "metrics": eval_rows,
    }
