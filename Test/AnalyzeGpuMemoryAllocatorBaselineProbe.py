"""Independent file-level checks for the opt-in M0 controlled creation probe; no GPU payload/residency claim."""
import csv
import json
import math
import statistics
import sys
from pathlib import Path
from BenchmarkData import Percentile


def Analyze(directory):
    directory = Path(directory)
    failures = []
    metrics = {}
    try:
        report = json.loads((directory / "creation-summary.json").read_text(encoding="utf-8-sig"))
        with (directory / "creation-samples.csv").open(encoding="utf-8-sig", newline="") as source:
            rows = list(csv.DictReader(source))
        if report.get("version") != 2 or report.get("status") != "PASS" or report.get("seed") != 17 or not report.get("application_finalized"):
            failures.append("Probe v2 status/seed/finalization differs")
        for field in ("expected", "created", "registered", "destroyed", "native_allocation_ready"):
            if report.get(field) != 300:
                failures.append(f"{field} must be exactly 300")
        if len(rows) != 300:
            failures.append("Missing or extra creation samples")
        seen = set()
        samples = {"buffer": [], "texture": []}
        requested_total = allocation_total = fence_ready_total = 0
        for index, row in enumerate(rows):
            texture = bool(index & 1)
            kind = "texture" if texture else "buffer"
            width = 32 << ((index // 2 + 17) % 5) if texture else 0
            requested = width * width * 4 if texture else 4096 << ((index // 2 + 17) % 9)
            if (int(row["sample_id"]) != index or row["kind"] != kind or int(row["width"]) != width or
                    int(row["height"]) != width or int(row["requested_bytes"]) != requested):
                failures.append(f"Descriptor stream differs at sample {index}")
            native_id = int(row["native_id"])
            if native_id <= 0 or native_id in seen:
                failures.append(f"Simultaneously live native identity duplicated/invalid at {index}")
            seen.add(native_id)
            allocation = int(row["allocation_bytes"])
            if int(row["alignment"]) not in (0, 65536):
                failures.append(f"Default native alignment differs at {index}")
            elapsed = float(row["create_cpu_ms"])
            if row["creation_fence_ready"] not in ("0", "1"):
                failures.append(f"Invalid creation readiness snapshot at {index}")
            else:
                fence_ready_total += int(row["creation_fence_ready"])
            if allocation < requested or row["desc_matches"] != "1" or row["allocation_ready"] != "1":
                failures.append(f"Native descriptor/size/readiness check failed at {index}")
            if not math.isfinite(elapsed) or elapsed < 0:
                failures.append(f"Invalid CPU timing at {index}")
            else:
                samples[kind].append(elapsed)
            requested_total += int(row["requested_bytes"])
            allocation_total += allocation
        if fence_ready_total != report["creation_fence_ready_snapshot"]:
            failures.append("Creation readiness snapshot count differs from complete CSV")
        if requested_total != report["requested_bytes"] or allocation_total != report["allocation_info_bytes"]:
            failures.append("Reported requested/allocation byte sums differ from complete CSV")
        for kind, values in samples.items():
            if len(values) != 150:
                failures.append(f"{kind} must contain 150 valid samples")
            metrics[kind] = dict(count=len(values), unit="ms", mean=statistics.mean(values) if values else None,
                                 p50=Percentile(values, 0.5) if values else None, p95=Percentile(values, 0.95) if values else None)
    except (OSError, ValueError, KeyError, TypeError) as error:
        failures.append(str(error))
    result = dict(status="FAIL" if failures else "PASS", failures=failures, metrics=metrics,
                  scope="Controlled post-scene RHIDevice CreateBuffer/CreateTexture calls; includes wrapper/Registry/CreateResourceSync/submit",
                  limitations="No initialized-content oracle; allocation-info bytes are not residency; destruction counts cover only probe natives after normal Application Finalize; creation-fence readiness is a snapshot")
    (directory / "creation-numeric-analysis.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    return result


if __name__ == "__main__":
    result = Analyze(sys.argv[1])
    print(json.dumps(result))
    raise SystemExit(result["status"] != "PASS")