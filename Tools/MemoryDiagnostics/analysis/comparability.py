"""Snapshot identity, comparability validation, and reconciliation eligibility guards."""

from pathlib import Path


def UnwrapValue(field):
    """Return concrete scalar/list/dict if present, or None when wrapped as Unknown({value: None, reason: ...})."""
    if isinstance(field, dict) and "value" in field and "reason" in field and len(field) == 2:
        return field["value"]
    return field


def _ExtractResolution(bundle):
    cfg = UnwrapValue(bundle["manifest"].get("configuration"))
    if isinstance(cfg, dict) and cfg.get("resolution"):
        return cfg["resolution"]
    stats = bundle.get("engine_stats") or {}
    for marker in reversed(stats.get("recent_markers") or ()):
        if marker.get("category") == "resize" and marker.get("detail"):
            return marker["detail"]
    inv = bundle.get("engine_inventory") or {}
    for item in inv.get("gpu_resources") or ():
        if item.get("name") == "BackBuffer" and item.get("width") and item.get("height"):
            return f"{item['width']}x{item['height']}"
    return None


def _ExtractScene(bundle):
    workload = bundle["manifest"].get("workload") or {}
    scene = UnwrapValue(workload.get("scene_fingerprint"))
    if scene:
        return scene
    cap = bundle.get("capture_meta") or {}
    if cap.get("Scene"):
        return cap["Scene"]
    stats = bundle.get("engine_stats") or {}
    for marker in reversed(stats.get("recent_markers") or ()):
        if marker.get("category") in ("scene_load", "scene_unload") and marker.get("detail"):
            return marker["detail"]
    return None


def _ExtractPhase(bundle):
    label = UnwrapValue(bundle["manifest"].get("label"))
    if label:
        return label
    stats = bundle.get("engine_stats") or {}
    markers = stats.get("recent_markers") or []
    if markers:
        return markers[-1].get("category")
    return None


def _ExtractBuildConfig(bundle):
    build = bundle["manifest"].get("build") or {}
    cfg = UnwrapValue(build.get("configuration"))
    if cfg:
        return cfg
    stats = bundle.get("engine_stats") or {}
    if stats.get("build_config"):
        return stats["build_config"]
    exe_path = UnwrapValue(bundle["snapshot"].get("process", {}).get("exe_path"))
    if isinstance(exe_path, str):
        low = exe_path.lower()
        if "\\debug\\" in low or "/debug/" in low:
            return "Debug"
        if "\\release\\" in low or "/release/" in low:
            return "Release"
    return None


def _ExtractConfigToggles(bundle):
    toggles = {}
    cfg = UnwrapValue(bundle["manifest"].get("configuration"))
    if isinstance(cfg, dict):
        for key, val in cfg.items():
            toggles[key] = UnwrapValue(val)
    src_manifest = bundle.get("source_manifest") or {}
    for key in ("tracy_on_demand", "pix", "debug_layer", "renderdoc", "ust", "frozen"):
        if key in src_manifest and key not in toggles:
            toggles[key] = UnwrapValue(src_manifest[key])
    if isinstance(src_manifest.get("engine_config"), dict):
        for key in ("pix", "debug_layer", "renderdoc"):
            if key in src_manifest["engine_config"] and key not in toggles:
                toggles[key] = src_manifest["engine_config"][key]
    cap = bundle.get("capture_meta") or {}
    for cap_k, norm_k in (("TracyOnDemand", "tracy_on_demand"), ("UST", "ust"), ("PIX", "pix")):
        if cap_k in cap and norm_k not in toggles:
            toggles[norm_k] = bool(cap[cap_k])
    stats = bundle.get("engine_stats") or {}
    if isinstance(stats.get("allocator"), dict):
        toggles.setdefault("detailed_tracking_available", stats["allocator"].get("detailed_tracking_available"))
    coll = bundle["snapshot"].get("collection", {})
    toggles.setdefault("frozen", coll.get("consistency") == "frozen")
    return {k: v for k, v in toggles.items() if v is not None}


def _ExtractGpuAdapter(bundle):
    stats = bundle.get("engine_stats") or {}
    dxgi = stats.get("dxgi") or {}
    if dxgi.get("available") and dxgi.get("adapter_name"):
        return dxgi["adapter_name"]
    adapters = bundle["manifest"].get("host", {}).get("gpu_adapters") or []
    if adapters:
        first = adapters[0]
        return first.get("description") or first.get("name") or str(first)
    return None


def ExtractDimensions(bundle):
    """Extract normalized comparability dimensions from a loaded RunBundle."""
    manifest = bundle["manifest"]
    snap = bundle["snapshot"]
    proc = snap.get("process", {})
    coll = snap.get("collection", {})
    build = manifest.get("build") or {}
    workload = manifest.get("workload") or {}
    host = manifest.get("host") or {}
    heap_cov = bundle.get("heap_coverage") or {}
    vad_cov = bundle.get("vad_coverage") or {}

    legacy_identity = bool(
        manifest.get("legacy_identity")
        or not isinstance(proc.get("creation_time_utc"), str)
        or not isinstance(proc.get("exe_path"), str)
    )
    return {
        "run_id": bundle["run_id"],
        "snapshot_id": bundle["snapshot_id"],
        "pid": proc.get("pid"),
        "creation_time_utc": UnwrapValue(proc.get("creation_time_utc")),
        "exe_path": UnwrapValue(proc.get("exe_path")),
        "exe_sha256": UnwrapValue(proc.get("exe_sha256")),
        "legacy_identity": legacy_identity,
        "mode": coll.get("mode"),
        "level": coll.get("level"),
        "consistency": coll.get("consistency"),
        "instrumentation": tuple(coll.get("instrumentation") or ()),
        "phase": _ExtractPhase(bundle),
        "case_id": UnwrapValue(workload.get("case_id")),
        "case_version": UnwrapValue(workload.get("case_version")),
        "scene_fingerprint": _ExtractScene(bundle),
        "resolution": _ExtractResolution(bundle),
        "build_configuration": _ExtractBuildConfig(bundle),
        "git_sha": UnwrapValue(build.get("git_sha")),
        "git_dirty": UnwrapValue(build.get("dirty")),
        "os": host.get("os"),
        "arch": host.get("arch"),
        "driver": UnwrapValue(host.get("driver")),
        "gpu_adapter": _ExtractGpuAdapter(bundle),
        "schema_version": snap.get("schema_version"),
        "parser_version": manifest.get("parser_version"),
        "config_toggles": _ExtractConfigToggles(bundle),
        "heap_stack_coverage_pct": heap_cov.get("stack_coverage_pct"),
        "heap_symbol_coverage_pct": heap_cov.get("symbol_coverage_pct"),
        "heap_exact_pdb_coverage_pct": heap_cov.get("exact_pdb_coverage_pct"),
        "heap_missing_stack_bytes": int(heap_cov["bytes"]["missing_stack"]) if heap_cov.get("bytes") else None,
        "vad_replay_depth": vad_cov.get("replay_depth"),
        "vad_exact_coverage_pct": vad_cov.get("exact_coverage_pct"),
        "vad_unknown_bytes": int(vad_cov["unknown_bytes"]) if vad_cov.get("unknown_bytes") is not None else None,
    }


def CheckSameSampleIdentity(left, right):
    """Strict identity check for exact reconciliation."""
    lp, rp = left["snapshot"].get("process", {}), right["snapshot"].get("process", {})
    if left["run_id"] != right["run_id"] or left["snapshot_id"] != right["snapshot_id"]:
        return False, f"Different run or snapshot identity ({left['run_id']}:{left['snapshot_id']} vs {right['run_id']}:{right['snapshot_id']})"
    if lp.get("pid") != rp.get("pid"):
        return False, f"Different PIDs ({lp.get('pid')} vs {rp.get('pid')})"
    if not isinstance(lp.get("creation_time_utc"), str) or lp.get("creation_time_utc") != rp.get("creation_time_utc"):
        return False, "Missing or mismatched process creation_time_utc; exact cross-sample join prohibited"
    if left["snapshot"].get("collection") != right["snapshot"].get("collection"):
        return False, "Different collection boundaries or consistency modes"
    return True, None


def AssessComparability(before_bundle, after_bundle, mode="standard", allow_change=()):
    """Evaluate comparability between two snapshots for statistical diff / regression / A/B."""
    if mode not in ("standard", "build_regression", "config_ab"):
        raise ValueError(f"Unsupported comparability mode {mode!r}")
    allowed = {item.strip() for item in (allow_change or ()) if item and item.strip()}
    if mode == "build_regression":
        allowed.add("git_sha")

    b_dim = ExtractDimensions(before_bundle)
    a_dim = ExtractDimensions(after_bundle)
    mismatches = []

    def _AddMismatch(dim, b_val, a_val, severity, affected, reason):
        mismatches.append({
            "dimension": dim,
            "before": b_val,
            "after": a_val,
            "severity": severity,
            "affected_metrics": affected,
            "reason": reason,
        })

    if b_dim["legacy_identity"] or a_dim["legacy_identity"]:
        _AddMismatch(
            "process_identity",
            {"pid": b_dim["pid"], "legacy": b_dim["legacy_identity"]},
            {"pid": a_dim["pid"], "legacy": a_dim["legacy_identity"]},
            "conditional",
            ["all"],
            "One or both snapshots have legacy/partial process identity; treated as conditional at best.",
        )

    if b_dim["level"] != a_dim["level"]:
        sev = "conditional" if "collection.level" in allowed else "blocking"
        _AddMismatch(
            "collection.level",
            b_dim["level"],
            a_dim["level"],
            sev,
            ["domain_attribution", "metrics"],
            f"Collection levels differ (L{b_dim['level']} vs L{a_dim['level']}); instrumentation coverage is not comparable.",
        )

    if b_dim["consistency"] != a_dim["consistency"]:
        # frozen vs non-frozen VMMap / non-atomic UMDH cannot be compared as equal heap denominators.
        sev = "conditional" if "collection.consistency" in allowed else "blocking"
        _AddMismatch(
            "collection.consistency",
            b_dim["consistency"],
            a_dim["consistency"],
            sev,
            ["heap", "os_region"],
            f"Consistency boundary changed ({b_dim['consistency']} vs {a_dim['consistency']}).",
        )

    if b_dim["mode"] != a_dim["mode"]:
        _AddMismatch(
            "collection.mode",
            b_dim["mode"],
            a_dim["mode"],
            "conditional",
            ["provenance"],
            f"Collection modes differ ({b_dim['mode']} vs {a_dim['mode']}).",
        )

    for dim, affected, desc in (
        ("build_configuration", ["all"], "Build configuration (e.g. Debug vs Release) changed"),
        ("case_id", ["all"], "Workload case_id changed"),
        ("case_version", ["all"], "Workload case_version changed"),
        ("scene_fingerprint", ["all"], "Scene fingerprint changed"),
        ("resolution", ["os_region", "engine_pool", "dxgi", "engine_resource"], "Viewport/BackBuffer resolution changed"),
        ("arch", ["all"], "CPU architecture changed"),
        ("gpu_adapter", ["dxgi", "wddm", "os_region"], "GPU adapter changed"),
    ):
        bv, av = b_dim[dim], a_dim[dim]
        if bv is not None and av is not None and bv != av:
            sev = "expected" if dim in allowed else "blocking"
            _AddMismatch(dim, bv, av, sev, affected, f"{desc} ({bv!r} -> {av!r}).")
        elif (bv is None) != (av is None):
            _AddMismatch(dim, bv, av, "conditional", affected, f"{desc} availability differs ({bv!r} -> {av!r}).")

    if b_dim["git_sha"] != a_dim["git_sha"] and (b_dim["git_sha"] is not None or a_dim["git_sha"] is not None):
        sev = "expected" if "git_sha" in allowed else "conditional"
        _AddMismatch(
            "git_sha",
            b_dim["git_sha"],
            a_dim["git_sha"],
            sev,
            ["callsite_rva", "code_changes"],
            "Git SHA changed" + (" (expected in build regression)" if sev == "expected" else " (not marked expected)"),
        )

    if b_dim["git_dirty"] is True or a_dim["git_dirty"] is True:
        _AddMismatch(
            "git_dirty",
            b_dim["git_dirty"],
            a_dim["git_dirty"],
            "conditional",
            ["all"],
            "Working tree was dirty in one or both builds.",
        )

    if b_dim["phase"] != a_dim["phase"] and (b_dim["phase"] is not None or a_dim["phase"] is not None):
        sev = "expected" if ("phase" in allowed or "label" in allowed) else "conditional"
        _AddMismatch("phase", b_dim["phase"], a_dim["phase"], sev, ["all"], f"Capture phase/label changed ({b_dim['phase']!r} -> {a_dim['phase']!r}).")

    if b_dim["vad_replay_depth"] and a_dim["vad_replay_depth"] and b_dim["vad_replay_depth"] != a_dim["vad_replay_depth"]:
        _AddMismatch(
            "vad_replay_depth",
            b_dim["vad_replay_depth"],
            a_dim["vad_replay_depth"],
            "blocking" if "vad_replay_depth" not in allowed else "conditional",
            ["virtual_memory"],
            f"VAD attribution replay depth changed ({b_dim['vad_replay_depth']} -> {a_dim['vad_replay_depth']}).",
        )

    # Configuration toggles comparison (especially important for config_ab).
    all_toggles = sorted(set(b_dim["config_toggles"]) | set(a_dim["config_toggles"]))
    changed_toggles = []
    for key in all_toggles:
        bv, av = b_dim["config_toggles"].get(key), a_dim["config_toggles"].get(key)
        if bv != av:
            changed_toggles.append(key)
            sev = "expected" if (key in allowed or f"config.{key}" in allowed) else ("blocking" if mode == "config_ab" else "conditional")
            _AddMismatch(f"config.{key}", bv, av, sev, ["all"], f"Runtime toggle {key} changed ({bv!r} -> {av!r}).")

    if mode == "config_ab" and not changed_toggles:
        _AddMismatch(
            "config_ab",
            b_dim["config_toggles"],
            a_dim["config_toggles"],
            "conditional",
            ["all"],
            "config_ab mode requested, but no known runtime toggle difference was recorded.",
        )

    # Coverage drift check (symbol/stack/VAD unknown shifting).
    coverage_drift = {}
    if b_dim["heap_stack_coverage_pct"] is not None and a_dim["heap_stack_coverage_pct"] is not None:
        stack_pct_delta = round(a_dim["heap_stack_coverage_pct"] - b_dim["heap_stack_coverage_pct"], 4)
        sym_pct_delta = round((a_dim["heap_symbol_coverage_pct"] or 0.0) - (b_dim["heap_symbol_coverage_pct"] or 0.0), 4)
        missing_delta = (a_dim["heap_missing_stack_bytes"] or 0) - (b_dim["heap_missing_stack_bytes"] or 0)
        coverage_drift["heap"] = {
            "stack_coverage_pct_before": b_dim["heap_stack_coverage_pct"],
            "stack_coverage_pct_after": a_dim["heap_stack_coverage_pct"],
            "stack_coverage_pct_delta": stack_pct_delta,
            "symbol_coverage_pct_before": b_dim["heap_symbol_coverage_pct"],
            "symbol_coverage_pct_after": a_dim["heap_symbol_coverage_pct"],
            "symbol_coverage_pct_delta": sym_pct_delta,
            "missing_stack_bytes_delta": missing_delta,
            "significant_drift": abs(stack_pct_delta) >= 1.0 or abs(sym_pct_delta) >= 1.0,
        }
    if b_dim["vad_exact_coverage_pct"] is not None and a_dim["vad_exact_coverage_pct"] is not None:
        vad_pct_delta = round(a_dim["vad_exact_coverage_pct"] - b_dim["vad_exact_coverage_pct"], 4)
        vad_unk_delta = (a_dim["vad_unknown_bytes"] or 0) - (b_dim["vad_unknown_bytes"] or 0)
        coverage_drift["virtual_memory"] = {
            "exact_coverage_pct_before": b_dim["vad_exact_coverage_pct"],
            "exact_coverage_pct_after": a_dim["vad_exact_coverage_pct"],
            "exact_coverage_pct_delta": vad_pct_delta,
            "unknown_bytes_delta": vad_unk_delta,
            "significant_drift": abs(vad_pct_delta) >= 1.0,
        }

    has_blocking = any(m["severity"] == "blocking" for m in mismatches)
    has_conditional = any(m["severity"] == "conditional" for m in mismatches)
    if has_blocking:
        status = "incomparable"
    elif has_conditional or coverage_drift.get("heap", {}).get("significant_drift") or coverage_drift.get("virtual_memory", {}).get("significant_drift"):
        status = "conditional"
    else:
        status = "comparable"

    return {
        "status": status,
        "mode": mode,
        "allowed_changes": sorted(allowed),
        "legacy_identity": b_dim["legacy_identity"] or a_dim["legacy_identity"],
        "before_dimensions": b_dim,
        "after_dimensions": a_dim,
        "mismatches": mismatches,
        "coverage_drift": coverage_drift,
        "can_claim_regression_pass": status == "comparable",
        "side_by_side_only": status == "incomparable",
    }
