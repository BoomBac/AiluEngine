"""Compare fresh-process replay medians and capture continuity/image deltas."""
import argparse
import hashlib
import json
import statistics
import struct
import sys
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("output")
parser.add_argument("--stage", default="cache")
parser.add_argument("--baseline-stage", default="baseline")
parser.add_argument("--native", action="store_true")
parser.add_argument("--summarize", action="store_true", help="Merge arbitrary-scene M0 diagnostics without numpy/Pillow or image claims")
parser.add_argument("--report-output",type=Path,help="Write derived summarize reports to this directory without touching source evidence")
args = parser.parse_args()
output = Path(args.output)
result = {}


def DeriveMemorySamples(path):
    from BlenderLinkPerformance import RecordMemoryPressure
    derived={"source_samples":str(path),"sample_count":0,"invalid_json_lines":0,
             "semantics":"Pressure is commit/limit from the same sample. Peak commit bytes and the final legacy limit are not a ratio."}
    with path.open(encoding="utf-8") as stream:
        for line in stream:
            try:
                sample=json.loads(line)
            except ValueError:
                derived["invalid_json_lines"]+=1
                continue
            derived["sample_count"]+=1
            RecordMemoryPressure(derived,sample)
    return derived


def summarize(path):
    """Keep owner windows and inclusive scopes separate; missing values remain null."""
    source = path if path.is_file() else path / "summary.json"
    manifest = json.loads(source.read_text(encoding="utf-8-sig"))
    runs = manifest.get("runs", [manifest])
    merged = {"schema_version": 1, "source_report": str(source), "status": manifest.get("status", "incomplete"), "runs": [],
        "semantics": ["Each process has an independent monotonic clock; only runner windows share a clock.",
                      "Phase and slow-item times are inclusive. Nested phases, queue waits and overlapping owner work cannot be added.",
                      "One run establishes an exploratory baseline, not stable throughput or a speedup.",
                      "Sender-drained/receiver-End/Engine-applied-End/maintenance-boundary/GPU-complete/quality are separate evidence levels.",
                      "New process and isolated asset project do not establish a cold OS disk cache."]}
    lines = ["# Blender Live Link performance diagnostics", "", f"Source: `{source}`", "",
             "Times below describe separate owner windows. Inclusive phases and accumulated queue waits must not be added.", ""]
    for row in runs:
        run_base = source.parent if (source.parent / "diagnostics").is_dir() else source.parent / row.get("run_id", "")
        owners_by_run = dict(row.get("diagnostic_runs", {}))
        for run_dir in (run_base / "diagnostics").glob("*"):
            if not run_dir.is_dir():
                continue
            owners = owners_by_run.setdefault(run_dir.name, {})
            for owner in ("engine_summary", "blender_summary"):
                candidate = run_dir / (owner + ".json")
                if not candidate.exists() and owner == "blender_summary":
                    candidate = run_dir / "blender_partial.json"
                if owner not in owners and candidate.exists():
                    try:
                        owners[owner] = dict(json.loads(candidate.read_text(encoding="utf-8")), source_report=str(candidate))
                    except (OSError, ValueError):
                        pass
            slow_path = run_dir / "slow_items.json"
            if "blender_summary" in owners and slow_path.exists():
                try:
                    owners["blender_summary"] = dict(owners["blender_summary"], slow_items=json.loads(slow_path.read_text(encoding="utf-8")).get("items", []))
                except (OSError, ValueError):
                    pass
        item = {key: row.get(key) for key in ("run_id", "status", "mode", "sync_mode", "error", "source", "source_sha256", "os_cache_state",
                    "runner_windows", "runner_send_drained_us", "runner_trigger_to_apply_end_us", "memory", "completion_audit", "quality_oracle")}
        sample_path=run_base/"memory_samples.jsonl"
        if sample_path.is_file():
            item["memory"]=dict(item.get("memory") or {},paired_derived=DeriveMemorySamples(sample_path),
                commit_limit_bytes_definition="Last sampled legacy limit; do not divide peak_commit_bytes by it. Use paired_derived peak_commit_pressure_ratio.")
        item["packet_scale"] = {key: row.get("recording", {}).get(key) for key in ("sha256", "bytes", "counts", "bytes_by_type", "begins", "ends")}
        item["exports"] = [{key: export.get(key) for key in ("generation_ms", "generation_cpu_ms", "export_and_drain_ms", "mode", "sync_runs",
                           "counts", "unique_geometry", "mesh_packets", "source_datablock_counts", "source_restored", "static_merge")}
                           for export in row.get("exports", [])]
        item["engine_imports"] = row.get("engine_imports")
        item["syncs"] = []
        for sync_id, owners in owners_by_run.items():
            sync = {"run_id": sync_id, "owners": {}}
            for owner, report in owners.items():
                top = sorted(({"phase": name, **phase} for name, phase in report.get("phases", {}).items()),
                             key=lambda phase: phase.get("total_us", 0), reverse=True)
                sync["owners"][owner] = {key: report.get(key) for key in ("status", "error", "host_pid", "wall_us", "generation_wall_us",
                        "generation_to_drain_us", "boundaries", "counters", "transport", "queue", "current", "last_entered_phase", "current_resource",
                        "current_sequence", "slow_items", "limitations")}
                sync["owners"][owner]["top_inclusive_phases"] = top[:20]
            item["syncs"].append(sync)
        merged["runs"].append(item)
        lines += [f"## {row.get('run_id')} — {row.get('mode')} / {row.get('status')}", "",
                  f"Input: `{row.get('source')}`; cache: {row.get('os_cache_state')}", "",
                  f"Quality evidence: {row.get('quality_oracle')}", ""]
        if row.get("error"):
            lines += [f"Failure: {row['error']}", ""]
        for sync in item["syncs"]:
            lines += [f"### Sync {sync['run_id']}", ""]
            for owner, report in sync["owners"].items():
                lines += [f"{owner}: {report.get('status')}", "", "| Inclusive phase | Count | Total ms | Max ms | Bytes |",
                          "|---|---:|---:|---:|---:|"]
                for phase in report["top_inclusive_phases"][:12]:
                    lines.append(f"| {phase['phase']} | {phase.get('count')} | {phase.get('total_us', 0) / 1000:.3f} | "
                                 f"{phase.get('max_us', 0) / 1000:.3f} | {phase.get('bytes')} |")
                lines.append("")
                slow = report.get("slow_items") or []
                if slow:
                    lines += ["Slow resources (inclusive; may contain parent and child scopes):", ""]
                    lines += [f"- {entry.get('kind')}: `{entry.get('resource')}` — {entry.get('duration_us', 0) / 1000:.3f} ms"
                              for entry in slow[:5]]
                    lines.append("")
        if item.get("memory"):
            lines += ["Sampled process peaks:", "", "```json", json.dumps(item["memory"], indent=2), "```", ""]
    destination = args.report_output or source.parent
    destination.mkdir(parents=True,exist_ok=True)
    (destination / "diagnostic_report.json").write_text(json.dumps(merged, indent=2), encoding="utf-8")
    (destination / "diagnostic_report.md").write_text("\n".join(lines), encoding="utf-8")
    print(json.dumps({"status": merged["status"], "report": str(destination / "diagnostic_report.json"), "runs": len(merged["runs"])}, indent=2))


if args.summarize:
    summarize(output)
    sys.exit(0)

import numpy as np
from PIL import Image

def geometry_hashes(stream):
    data = stream.read_bytes()
    offset = 0
    values = []
    while offset < len(data):
        _, version, kind, size, _ = struct.unpack_from("<IHHIQ", data, offset)
        payload = data[offset + 20:offset + 20 + size]
        if version != 1 or len(payload) != size:
            raise RuntimeError("Invalid recorded packet")
        if kind == 20:
            values.append(hashlib.sha256(payload[44:]).hexdigest())
        offset += 20 + size
    return sorted(values)

for name in ("bmw", "classroom"):
    trials = (0,) if args.native else (1, 2)
    before = [json.loads((output / args.baseline_stage / f"{name}_{trial}" / "metrics.json").read_text())
        for trial in trials]
    after = [json.loads((output / args.stage / f"{name}_{trial}" / "metrics.json").read_text()) for trial in trials]
    source_packets = output / args.baseline_stage / f"{name}_0" / "packets.bin"
    packet_hash = (hashlib.sha256(source_packets.read_bytes()).hexdigest() if source_packets.exists()
                   else before[0]["packet_sha256"])
    metrics = {}
    for key in ("total_ms", "apply_ms", "bvh_ms", "bvh_count"):
        baseline = statistics.median(row[key] for row in before)
        optimized = statistics.median(row[key] for row in after)
        metrics[key] = {"before": baseline, "after": optimized, "reduction_percent": (1 - optimized / baseline) * 100}
    images = {}
    for kind in ("geometry", "final"):
        groups = []
        integrity = []
        baseline_trial = 0 if (output / args.baseline_stage / f"{name}_0" / kind).exists() else 1
        for stage, trial in ((args.baseline_stage, baseline_trial), (args.stage, 0 if args.native else 1)):
            manifests = list((output / stage / f"{name}_{trial}" / kind).rglob("capture.json"))
            if len(manifests) != 1:
                raise RuntimeError("Missing or ambiguous capture")
            manifest_path = manifests[0]
            manifest = json.loads(manifest_path.read_text())
            frames = sorted(manifest["frames"], key=lambda frame: frame["capture_index"])
            arrays = [np.asarray(Image.open(manifest_path.parent / frame["file"]).convert("RGB"), dtype=np.float32)
                for frame in frames]
            frame_ids = [frame["engine_frame"] for frame in frames]
            integrity.append({"stage": stage, "frames": frame_ids,
                "contiguous": len(frames) == 3 and all(b - a == 1 for a, b in zip(frame_ids, frame_ids[1:])),
                "finite": all(np.isfinite(array).all() for array in arrays), "shape": arrays[0].shape})
            groups.append(arrays)
        delta = np.abs(groups[0][0] - groups[1][0])
        images[kind] = {"integrity": integrity, "rms_8bit": float(np.sqrt(np.mean(delta * delta))),
            "p99_8bit": float(np.percentile(delta, 99)), "max_8bit": float(delta.max()),
            "changed_pixel_fraction": float(np.mean(np.any(delta > 0, axis=2))),
            "baseline_adjacent_rms": float(np.sqrt(np.mean((groups[0][0] - groups[0][1]) ** 2)))}
    result[name] = {"metrics": metrics, "images": images,
        "identical_packet_stream": (None if args.native else
            all(row["packet_sha256"] == packet_hash for row in before + after)),
        "import_pass": all(row["apply_failures"] == 0 and not row["queue_overflow"] for row in before + after)}
    if args.native:
        result[name]["equivalent_geometry_stream"] = geometry_hashes(source_packets) == geometry_hashes(
            output / args.stage / f"{name}_0" / "packets.bin")
        result[name]["export_ms"] = {"before": before[0]["export"]["generation_ms"],
            "after": after[0]["export"]["generation_ms"]}
(output / f"{args.stage}-comparison.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
print(json.dumps(result, indent=2))
