"""Inventory the inputs to the historical replay without modifying them."""

import argparse
import csv
import hashlib
import json
import re
import shutil
import subprocess
import uuid
from pathlib import Path

from historical_replay import kBaseline, kFrozen, kPrivate, kWddm, ReadJson, Require


def FileIdentity(path):
    with path.open("rb") as file:
        digest = hashlib.file_digest(file, "sha256").hexdigest()
    return {"bytes": path.stat().st_size, "sha256": digest}


def ToolOutput(exe, *arguments):
    return subprocess.run([str(exe), *map(str, arguments)], check=True, capture_output=True, text=True).stdout


def BuildIdentity(root, pdb_root, llvm):
    records = []
    with (root / "heap-accounting/binary-hashes.csv").open(encoding="utf-8-sig", newline="") as file:
        historical = {Path(row["Path"]).name: row["Hash"].lower() for row in csv.DictReader(file)}
    for name, pdb in (("Editor.exe", pdb_root / "editor/bin/x64/debug/Editor.pdb"),
                      ("Engine_d.dll", pdb_root / "engine/lib/x64/Debug/Engine_d.pdb")):
        image = root / "heap-accounting/runtime" / name
        record = FileIdentity(image)
        Require(record["sha256"] == historical[name], f"Archived image changed: {name}")
        cv = ToolOutput(llvm / "llvm-readobj.exe", "--coff-debug-directory", image)
        guid = str(uuid.UUID(bytes_le=bytes.fromhex(re.search(r"PDBGUID: \(([A-Fa-f0-9 ]+)\)", cv)[1])))
        age = int(re.search(r"PDBAge: (\d+)", cv)[1])
        pdb_info = ToolOutput(llvm / "llvm-pdbutil.exe", "dump", "-summary", pdb)
        Require(guid == re.search(r"GUID: \{([\w-]+)\}", pdb_info)[1].lower()
                and age == int(re.search(r"Age: (\d+)", pdb_info)[1]), f"PDB GUID/age mismatch: {name}")
        records.append({"relative_image": image.relative_to(root).as_posix(), **record, "pdb_guid": guid, "pdb_age": age,
                        "pdb_path": str(pdb), "pdb": FileIdentity(pdb)})
    return records


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-root", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--pdb-root", type=Path, required=True)
    parser.add_argument("--llvm-bin", type=Path, required=True)
    args = parser.parse_args()
    root, out = args.evidence_root.resolve(), args.out.resolve()
    Require(not out.is_relative_to(root), "Output must be outside the read-only evidence root")
    out.mkdir(parents=True, exist_ok=True)
    f, w, p = kFrozen, kWddm / "continued", kPrivate
    versions = {"vmmap": "3.4", "cdb": "10.0.17763.132 AMD64", "umdh_installed": "10.0.17763.132",
                "tracy": {"value": None, "reason": "Archive identifies the startup option, not the client build version"}}
    frozen_process = ReadJson(root / f / "process.json")
    frozen_times = list(csv.DictReader((root / f / "capture-times.csv").read_text(encoding="utf-8-sig").splitlines()))
    run_data = {
        "baseline": {"pid": 24120, "process_created": None, "capture_age_seconds": 63.292087, "legacy_identity": True,
                     "notes": "Exact creation/capture timestamps unavailable. Editor startup log begins 2026-11-25 11:54:37 local.",
                     "tracy_on_demand": True, "debugger": False, "ust": False, "frozen": False},
        "frozen": {"pid": frozen_process["pid"], "process_created": frozen_process["started"], "capture_intervals": frozen_times,
                   "tracy_on_demand": True, "debugger": "CDB startup UST flag and non-invasive dump", "ust": True, "frozen": True},
        "wddm": {**ReadJson(root / w / "capture.json"), "debugger": "CDB command script", "frozen": False},
        "private_rw": {**ReadJson(root / p / "capture.json"), "debugger": "CDB command script", "frozen": False},
    }
    for run, directory in (("baseline", Path("runtime")), ("frozen", Path("heap-accounting/runtime")),
                           ("wddm", kWddm / "runtime"), ("private_rw", kWddm / "runtime")):
        config_path = directory / "EngineConfig.json"
        config = ReadJson(root / config_path)
        run_data[run]["engine_config"] = {"path": config_path.as_posix(), **FileIdentity(root / config_path),
                                         "pix": config["_enable_pix"], "debug_layer": config["_enable_d3d12_debug_layer"],
                                         "renderdoc": config["_enable_rdc"], "provenance": "Archived isolated runtime configuration"}
    recipes = {
        "baseline": "VMMap -accepteula -p <verified PID> <output.csv>",
        "frozen": "See archived cdb-launch.log, dump.log and cdb-full-walk.txt. Replay with historical_replay.py.",
        "wddm": "See continued/trace.cdb and continued/build.cmd. Replay with the preserved attribute_spans.py.",
        "private_rw": "See trace.cdb and build.cmd. Replay with historical_replay.py.",
    }
    entries = []

    def record(run, folder, names, role):
        for name in names.split():
            path = folder / name
            source = root / path
            entries.append({"run_id": run, "relative_path": path.as_posix(), "role": role, "source": "original local evidence root",
                            "invocation_reference": recipes[run], **FileIdentity(source)})

    record("baseline", kBaseline.parent, "tracy-on-demand-63s.vmmap.csv tracy-on-demand-times.csv tracy-on-demand-editor.log", "input")
    record("frozen", f, "editor.dmp before-dump.umdh.txt after-dump.umdh.txt cdb-full-walk.txt frozen-adjacent.vmmap.csv process.json capture-times.csv cdb-launch.log dump.log", "input")
    record("frozen", f, "heap-accounting-frozen.json recovered-missing/coverage.json recovered-missing/modules.csv recovered-missing/call-sites.csv recovered-missing/stacks.csv", "derived")
    record("wddm", w, "trace.log trace.err same-pid.vmmap.csv capture.json capture-timeline.json ready-35.vmmap.csv ready-60.vmmap.csv build.log", "input")
    record("wddm", w, "region-origins.csv live-commit-spans.csv summary.json", "derived")
    record("private_rw", p, "trace.log trace.err capture.json same-pid.vmmap.csv build.log", "input")
    record("private_rw", p, "target-commit-origins.csv target-origin.json", "derived")
    candidates = (("frozen", "analyze_heap.py heap-accounting/query_heap.py heap-accounting/account_heap.py heap-accounting/frozen/recover_missing_stacks.py"),
                  ("wddm", "writecombine/writecombine_report.py writecombine/frozen_owners.py writecombine/map_trace_report.py writecombine/wddm_trace_report.py writecombine/live/capture-d3d-maps.cdb writecombine/wddm-lock/lock.cdb"),
                  ("wddm", " ".join((w / name).as_posix() for name in ("attribute_spans.py", "trace.cdb", "wcprobe.cpp", "build.cmd"))
                   + " " + (kWddm / "run/attribute_vads.py").as_posix()),
                  ("private_rw", " ".join((p / name).as_posix() for name in ("trace.cdb", "wcprobe.cpp", "build.cmd"))))
    for run, paths in candidates:
        record(run, Path(), paths, "preserved_script")
    for row in entries:
        if row["role"] == "preserved_script":
            rel = Path(row["relative_path"])
            target = out / "preserved" / rel
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(root / rel, target)
            Require(FileIdentity(target)["sha256"] == row["sha256"], f"Copy verification failed: {rel}")
    Require(len({row["relative_path"] for row in entries}) == len(entries), "Duplicate evidence paths")
    result = {"schema_version": 1, "evidence_root": str(root), "runs": run_data, "tool_versions": versions,
              "builds": BuildIdentity(root, args.pdb_root, args.llvm_bin), "files": entries,
              "missing": ["Historical Git commit for the provided PE binaries", "Baseline exact creation/capture timestamps",
                          "NVIDIA private symbols", "Original short launch/orchestration scripts existed as shell calls"]}
    (out / "evidence_index.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    print(f"Indexed {len(entries)} paths, with verified Debug PE/PDB identities")


if __name__ == "__main__":
    main()
