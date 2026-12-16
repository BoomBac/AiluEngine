"""Read-only join over an existing diagnostics report; never records time, reads paths, or guesses identities.

Current SyncRun schema v1 has no sufficient correlation fields and is deliberately unavailable. A report may
carry additive ``analysis_correlation`` and ``bake_batches`` metadata from its existing collector. The caller
supplies the expected run and source/exporter/quality signatures, plus snapshot-ID -> stable-source-locator
and snapshot-ID -> effective-resolution maps. Snapshot-local IDs are never cross-process join keys.
"""
import math
import re

kMaxBatches = 65536
kMaxBatchIdentities = 256
kMaxIdentities = 200000
kMaxTextBytes = 8192
kMaxRankedBatches = 10


def _Text(value):
    return isinstance(value, str) and 0 < len(value.encode("utf-8")) <= kMaxTextBytes and "\0" not in value


def _Integer(value):
    return isinstance(value, int) and not isinstance(value, bool)


def _Unavailable(reason, run_id="", planned=0):
    return {"status": "unavailable", "reason": reason, "run_id": run_id,
            "coverage": {"planned_identity_count": planned, "matched_identity_count": 0, "batch_count": 0,
                         "complete_identity_coverage": False, "has_more": False}, "batches": []}


def MatchTiming(snapshot_signature, report, mode, resolutions, identity_locators):
    """Fail closed unless every recorded batch has exact run/source/version/mode/quality/identity evidence.

    ``snapshot_signature`` requires expected_run_id, source_signature, exporter_signature, quality_signature.
    The report's optional analysis_correlation schema v1 carries the latter three signatures, sync_mode and
    complete_batches=true. Each bake_batches entry requires batch_id, run_id, identity_locators, resolution,
    inclusive_batch_wall_us, semantics='inclusive_batch_wall', executed, cache_hit and pass_count. Stable
    locators are opaque, caller-owned source equivalence keys, never names or ephemeral snapshot IDs alone.
    A batch involving several identities remains one inclusive batch; no per-material allocation is invented.
    Every batch is verified and counted, while the result returns only the ten slowest batches by inclusive wall.
    """
    if not isinstance(report, dict):
        return _Unavailable("no_timing_report")
    run_id = report.get("run_id", "")
    run_id = run_id if _Text(run_id) else ""
    if mode not in {"full", "preview"}:
        return _Unavailable("invalid_analysis_mode", run_id)
    if not isinstance(snapshot_signature, dict):
        return _Unavailable("snapshot_correlation_unavailable", run_id)
    required = ("expected_run_id", "source_signature", "exporter_signature", "quality_signature")
    if any(not _Text(snapshot_signature.get(key)) for key in required):
        return _Unavailable("snapshot_correlation_unavailable", run_id)
    if not run_id or run_id != snapshot_signature["expected_run_id"]:
        return _Unavailable("run_id_mismatch", run_id)
    correlation = report.get("analysis_correlation")
    if not isinstance(correlation, dict) or correlation.get("schema_version") != 1:
        return _Unavailable("report_has_no_verified_analysis_correlation", run_id)
    if report.get("schema_version") != 1:
        return _Unavailable("unsupported_diagnostics_schema", run_id)
    for key in ("source_signature", "exporter_signature", "quality_signature"):
        if correlation.get(key) != snapshot_signature[key]:
            return _Unavailable(key + "_mismatch", run_id)
    # SyncRun.mode is cold/warm, so it must never be interpreted as the full/preview material policy.
    if correlation.get("sync_mode") != mode:
        return _Unavailable("sync_mode_mismatch", run_id)
    if (report.get("generation_complete") is not True or report.get("sender_drained") is not True or
            report.get("status") != "sender_drained" or correlation.get("complete_batches") is not True):
        return _Unavailable("timing_run_or_batch_coverage_incomplete", run_id)
    if (not isinstance(identity_locators, dict) or len(identity_locators) > kMaxIdentities or not isinstance(resolutions, dict) or
            set(resolutions) != set(identity_locators)):
        return _Unavailable("snapshot_identity_coverage_unavailable", run_id)
    planned = len(identity_locators)
    locator_ids = {}
    for identity_id, locator in identity_locators.items():
        if (not _Text(identity_id) or not _Text(locator) or re.fullmatch(r"(?:identity|material|object|readonly)_\d+", locator) or
                locator in locator_ids or not _Integer(resolutions[identity_id]) or resolutions[identity_id] <= 0):
            return _Unavailable("invalid_or_ephemeral_identity_locator", run_id, planned)
        locator_ids[locator] = identity_id
    batches = report.get("bake_batches")
    if not isinstance(batches, list) or len(batches) > kMaxBatches:
        return _Unavailable("bounded_batch_records_unavailable", run_id, planned)
    result, batch_ids, matched, executed_ids, cached_ids = [], set(), set(), set(), set()
    for batch in batches:
        if not isinstance(batch, dict):
            return _Unavailable("invalid_batch_record", run_id, planned)
        batch_id, locators = batch.get("batch_id"), batch.get("identity_locators")
        if (not _Text(batch_id) or batch_id in batch_ids or batch.get("run_id") != run_id or not isinstance(locators, list) or
                not 1 <= len(locators) <= kMaxBatchIdentities or any(not _Text(value) for value in locators) or
                len(set(locators)) != len(locators)):
            return _Unavailable("invalid_duplicate_or_wrong_run_batch", run_id, planned)
        if any(value not in locator_ids for value in locators):
            return _Unavailable("identity_locator_mismatch", run_id, planned)
        resolution = batch.get("resolution")
        if not _Integer(resolution) or any(resolutions[locator_ids[value]] != resolution for value in locators):
            return _Unavailable("resolution_mismatch", run_id, planned)
        duration, passes = batch.get("inclusive_batch_wall_us"), batch.get("pass_count")
        executed, cache_hit = batch.get("executed"), batch.get("cache_hit")
        if (batch.get("semantics") != "inclusive_batch_wall" or isinstance(duration, bool) or not isinstance(duration, (int, float)) or
                not math.isfinite(duration) or duration < 0 or not _Integer(passes) or passes < 0 or
                not isinstance(executed, bool) or not isinstance(cache_hit, bool) or (executed and cache_hit) or
                (executed and passes == 0) or (not executed and passes != 0)):
            return _Unavailable("invalid_timing_or_execution_semantics", run_id, planned)
        ids = [locator_ids[value] for value in locators]
        result.append({"batch_id": batch_id, "run_id": run_id, "identity_ids": ids, "identity_locators": list(locators),
                       "resolution": resolution, "inclusive_batch_wall_us": float(duration), "semantics": "inclusive_batch_wall",
                       "executed": executed, "cache_hit": cache_hit, "pass_count": passes, "per_material_wall_us": None})
        batch_ids.add(batch_id)
        matched.update(ids)
        if executed:
            executed_ids.update(ids)
        if cache_hit:
            cached_ids.update(ids)
    return {"status": "matched", "reason": "verified_inclusive_batches" if batches else "verified_no_material_batches", "run_id": run_id,
            "coverage": {"mode": mode, "planned_identity_count": planned, "matched_identity_count": len(matched), "executed_identity_count": len(executed_ids),
                         "cache_hit_identity_count": len(cached_ids), "batch_count": len(result), "complete_identity_coverage": len(matched) == planned,
                         "has_more": len(result) > kMaxRankedBatches},
            "batches": sorted(result, key=lambda value: (-value["inclusive_batch_wall_us"], value["batch_id"]))[:kMaxRankedBatches]}
