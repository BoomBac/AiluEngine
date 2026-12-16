"""Pure Python verification of the read-only diagnostics timing join, without Blender or a second profiler."""
import argparse
from copy import deepcopy
import importlib.util
import json
from pathlib import Path


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    if not output.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()):
        parser.error("Use a task-specific F: artifact directory")
    output.mkdir(parents=True, exist_ok=True)
    source = Path(__file__).resolve().parents[2] / "Tools/Blender/ailu_live_link/analysis_timing.py"
    spec = importlib.util.spec_from_file_location("analysis_timing_under_test", source)
    adapter = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(adapter)
    signature = {"expected_run_id": "run-current", "source_signature": "scene-dependencies-v1",
                 "exporter_signature": "rules-blender-addon-v1", "quality_signature": "native-full-quality-v1"}
    locators = {"identity_1": "source:v1:shared-mesh/slots/scale:material-a", "identity_2": "source:v1:object-b:material-b"}
    resolutions = {key: 2048 for key in locators}
    report = {"schema_version": 1, "run_id": "run-current", "mode": "cold", "status": "sender_drained",
              "generation_complete": True, "sender_drained": True,
              "analysis_correlation": {"schema_version": 1, "source_signature": signature["source_signature"],
                  "exporter_signature": signature["exporter_signature"], "quality_signature": signature["quality_signature"],
                  "sync_mode": "full", "complete_batches": True},
              "bake_batches": [{"batch_id": "batch-1", "run_id": "run-current", "identity_locators": list(locators.values()),
                  "resolution": 2048, "inclusive_batch_wall_us": 9000000, "semantics": "inclusive_batch_wall",
                  "executed": True, "cache_hit": False, "pass_count": 4}]}
    checks = []

    def Check(name, condition):
        checks.append({"name": name, "passed": bool(condition)})
        if not condition:
            raise AssertionError(name)

    def Match(value=report, source_signature=signature, mode="full", sizes=resolutions, ids=locators):
        previous = deepcopy((value, source_signature, sizes, ids))
        result = adapter.MatchTiming(source_signature, value, mode, sizes, ids)
        Check("inputs remain read-only: " + result["reason"], (value, source_signature, sizes, ids) == previous)
        return result

    result = Match()
    Check("same run/source/exporter/quality/resolution/stable identity match", result["status"] == "matched" and
          result["coverage"]["matched_identity_count"] == 2 and result["coverage"]["mode"] == "full" and result["run_id"] == "run-current")
    Check("multi-material batch stays one inclusive batch with no equal allocation", len(result["batches"]) == 1 and
          result["batches"][0]["inclusive_batch_wall_us"] == 9000000 and result["batches"][0]["per_material_wall_us"] is None)
    ranked = deepcopy(report)
    ranked["bake_batches"] = [{**deepcopy(report["bake_batches"][0]), "batch_id": "rank-" + str(index), "inclusive_batch_wall_us": index + 1}
                              for index in range(12)]
    ranked_result = Match(ranked)
    Check("ranking is bounded Top10 with full batch coverage and no time redistribution", len(ranked_result["batches"]) == 10 and
          ranked_result["coverage"]["batch_count"] == 12 and ranked_result["coverage"]["has_more"] is True and
          ranked_result["batches"][0]["batch_id"] == "rank-11" and
          all(value["per_material_wall_us"] is None for value in ranked_result["batches"]))
    Check("no report is explicitly unavailable", Match(None)["reason"] == "no_timing_report")
    for key in ("source_signature", "exporter_signature", "quality_signature"):
        changed = deepcopy(report)
        changed["analysis_correlation"][key] += "-stale"
        Check("reject " + key, Match(changed)["reason"] == key + "_mismatch")
    changed = deepcopy(report)
    changed["run_id"] = "stale-run"
    Check("reject stale run", Match(changed)["reason"] == "run_id_mismatch")
    Check("reject mode mismatch", Match(mode="preview")["reason"] == "sync_mode_mismatch")
    changed = deepcopy(report)
    changed["bake_batches"][0]["resolution"] = 1024
    Check("reject different per-material resolution", Match(changed)["reason"] == "resolution_mismatch")
    changed = deepcopy(report)
    changed["bake_batches"][0]["identity_locators"][0] = "source:v1:unknown"
    Check("reject unknown identity", Match(changed)["reason"] == "identity_locator_mismatch")
    changed = deepcopy(report)
    changed.pop("analysis_correlation")
    Check("old diagnostics stays unavailable despite source path and same run", Match(changed)["reason"] == "report_has_no_verified_analysis_correlation")
    changed = deepcopy(report)
    changed["bake_batches"].append(deepcopy(changed["bake_batches"][0]))
    Check("duplicate batch cannot double-count", Match(changed)["status"] == "unavailable")
    for value in (float("nan"), float("inf"), -1, True):
        changed = deepcopy(report)
        changed["bake_batches"][0]["inclusive_batch_wall_us"] = value
        Check("reject invalid duration " + repr(value), Match(changed)["status"] == "unavailable")
    changed = deepcopy(report)
    changed["bake_batches"][0].update(executed=False, cache_hit=True, pass_count=0, inclusive_batch_wall_us=0)
    result = Match(changed)
    Check("cache hit does not become an executed bake", result["coverage"]["executed_identity_count"] == 0 and
          result["coverage"]["cache_hit_identity_count"] == 2)
    changed = deepcopy(report)
    changed["sender_drained"] = False
    Check("incomplete transport/run does not become current timing", Match(changed)["status"] == "unavailable")
    Check("snapshot-local IDs cannot join across processes", Match(ids={"identity_1": "identity_1", "identity_2": "identity_2"})["status"] == "unavailable")
    legacy = Path("F:/AiluEngine/TestArtifacts/blp1/shed-subset-01/diagnostics/f9497843-0f9f-4349-87b1-61fbdce04b88/blender_summary.json")
    actual = None
    if legacy.is_file():
        historical = json.loads(legacy.read_text(encoding="utf-8"))
        actual_signature = {**signature, "expected_run_id": historical["run_id"]}
        actual = Match(historical, source_signature=actual_signature)
        Check("actual historical performance schema is unavailable without correlation", actual["reason"] == "report_has_no_verified_analysis_correlation")
    receipt = {"status": "PASS", "evidence": "pure Python read-only join; no Blender/Editor/timing instrumentation executed",
               "checks": checks, "actual_historical_report": str(legacy) if actual else None, "actual_historical_result": actual}
    (output / "summary.json").write_text(json.dumps(receipt, indent=2), encoding="utf-8")
    print(json.dumps({"status": "PASS", "checks": len(checks), "historical_reason": actual["reason"] if actual else None}))


if __name__ == "__main__":
    Main()
