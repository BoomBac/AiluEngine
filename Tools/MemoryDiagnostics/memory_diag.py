#!/usr/bin/env python3
"""Collect and replay read-only Windows process memory snapshots."""

import argparse
import hashlib
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import time
import uuid
from datetime import datetime
from pathlib import Path

from analysis.compare import DiffRuns, FormatDiffMarkdown
from analysis.growth import AnalyzeGrowth, FormatGrowthMarkdown
from analysis.heap_pipeline import AnalyzeHeapArtifacts, FormatHeapReportSection, FormatHeapTop
from analysis.reconcile import FormatReconcileMarkdown, ReconcileRun
from analysis.report_builder import (
    BuildMultiRunReportData,
    BuildMultiRunReportMarkdown,
    BuildRunReportData,
    BuildRunReportMarkdown,
)
from analysis.rules import EvaluateDiffRules, EvaluateGrowthRules, FormatRulesMarkdown
from analysis.run_loader import LoadRunBundle
from analysis.vad_pipeline import FinalizeVirtualMemoryRun, FormatVirtualMemoryReportSection, FormatVirtualMemoryTop
from analysis.virtual_memory import (
    AttributeVirtualMemoryRegions,
    ImportDerivedOriginCsv,
    ParseVadProbeTrace,
    ReplayHistoricalPrivateRw,
    ReplayHistoricalWriteCombine,
    StandardizeVmmapRegions,
)
from capture.heap_capture import (
    LaunchWithUst,
    LocateCdb,
    LocateDebuggerTool,
    LocateLlvmTool,
    LocateUmdh,
    RunFrozenDump,
    RunOfflineHeapWalk,
    RunUmdh,
    StopOwnedProcess,
)
from capture.engine_ipc import DiscoverSessionPipe, InvokeAutomationPipe
from capture.vad_capture import (
    BuildVadProbeDll,
    ProbeEtwSessionCapability,
    QueryDisplayAdapters,
    RunVadCdbLaunchTrace,
    ScanVirtualMemory,
    StopEtwSession,
    VadProbePrerequisites,
)
from process_info import DependencyBlocked, ReadProcess, UtcNow, VerifyProcess
from vmmap import DecodeVmmap, DetailCoverage, WriteCombine

kParserVersion = 1
kMaxSamples = 300
kLargeArtifactCopyThreshold = 64 * 1024 * 1024
kHidden = getattr(subprocess, "CREATE_NO_WINDOW", 0)
kMetricNames = {"size": "Virtual size", "commit": "Commit", "private_commit": "Private commit", "working_set": "Working set"}
kRepoRoot = Path(__file__).resolve().parents[2]


def Unknown(reason):
    return {"value": None, "reason": reason}


def Identity(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def WriteText(path, data):
    with tempfile.NamedTemporaryFile(mode="w", dir=path.parent, encoding="utf-8", newline="\n", delete=False) as file:
        temp = Path(file.name)
        try:
            file.write(data)
        except BaseException:
            file.close()
            temp.unlink(missing_ok=True)
            raise
    try:
        temp.replace(path)
    finally:
        temp.unlink(missing_ok=True)


def WriteJson(path, data):
    WriteText(path, json.dumps(data, indent=2, ensure_ascii=False) + "\n")


def ReadJson(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def LocateVmmap(explicit=None):
    override = explicit or os.environ.get("MEMORYDIAG_VMMAP")
    if override:
        path = Path(override).expanduser().resolve()
        return path if path.is_file() else None
    for name in ("vmmap64.exe", "vmmap.exe"):
        if path := shutil.which(name):
            return Path(path)
    return None


def ToolVersions(paths):
    if platform.system() != "Windows" or not shutil.which("powershell.exe") or not paths:
        return {}
    env = {**os.environ, "MEMORYDIAG_TOOL_PATHS": json.dumps([str(path) for path in paths])}
    script = ("$l=ConvertFrom-Json $env:MEMORYDIAG_TOOL_PATHS; $o=@{}; foreach($p in $l){"
              "$o[$p]=(Get-Item -LiteralPath $p).VersionInfo.FileVersion}; ConvertTo-Json -InputObject $o -Compress")
    try:
        probe = subprocess.run(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", script], env=env,
                               capture_output=True, text=True, timeout=5, creationflags=kHidden, check=True)
        return json.loads(probe.stdout)
    except (OSError, subprocess.SubprocessError, json.JSONDecodeError):
        return {}


def Doctor(args):
    tools = {
        "vmmap": LocateVmmap(args.vmmap),
        "cdb": LocateCdb(getattr(args, "cdb", None)),
        "umdh": LocateUmdh(getattr(args, "umdh", None)),
        "gflags": LocateDebuggerTool("gflags.exe"),
        "dbghelp": LocateDebuggerTool("dbghelp.dll"),
        "wpr": LocateDebuggerTool("wpr.exe") or (Path(shutil.which("wpr.exe")) if shutil.which("wpr.exe") else None),
        "xperf": LocateDebuggerTool("xperf.exe") or (
            Path(os.environ.get("ProgramFiles(x86)", "/nonexistent")) / "Windows Kits/10/Windows Performance Toolkit/xperf.exe"
            if (Path(os.environ.get("ProgramFiles(x86)", "/nonexistent")) / "Windows Kits/10/Windows Performance Toolkit/xperf.exe").is_file()
            else (Path(shutil.which("xperf.exe")) if shutil.which("xperf.exe") else None)
        ),
        "llvm-symbolizer": LocateLlvmTool("llvm-symbolizer.exe", getattr(args, "llvm_symbolizer", None)),
        "llvm-pdbutil": LocateLlvmTool("llvm-pdbutil.exe", getattr(args, "llvm_pdbutil", None)),
        "llvm-readobj": LocateLlvmTool("llvm-readobj.exe"),
    }
    if tools["dbghelp"] is None:
        sys32 = Path(os.environ.get("SystemRoot", "/nonexistent")) / "System32/dbghelp.dll"
        if sys32.is_file():
            tools["dbghelp"] = sys32
    versions = ToolVersions([path for path in tools.values() if path])
    available = platform.system() == "Windows"
    probe = None
    if available:
        try:
            ReadProcess(os.getpid())
        except (OSError, DependencyBlocked) as exc:
            available, probe = False, str(exc)
    output = Path(args.out or Path.cwd()).resolve()
    nearest = next(parent for parent in (output, *output.parents) if parent.exists())
    vad_prereq = VadProbePrerequisites()
    return {
        "status": "ready" if available and tools["vmmap"] else "partial",
        "platform": platform.platform(),
        "arch": platform.machine(),
        "python": platform.python_version(),
        "l0": available,
        "l1": available and bool(tools["vmmap"]),
        "l2_umdh": available and bool(tools["umdh"]),
        "l2_frozen": available and bool(tools["cdb"] and tools["umdh"]),
        "l3_vad_snapshot": available,
        "l3_cdb_trace": available and vad_prereq["ready"],
        "vad_probe_prerequisites": vad_prereq,
        "gpu_adapters": QueryDisplayAdapters() if available else [],
        "symbolizer_ready": bool(tools["llvm-symbolizer"] and tools["llvm-pdbutil"]),
        "l0_reason": probe if probe else (None if available else "Windows is required for live sampling"),
        "tools": {
            name: {
                "path": str(path),
                "version": versions.get(str(path)) if versions.get(str(path)) not in (None, "", "0")
                else Unknown("File version unavailable"),
            } if path else Unknown("Supply a tool path or put it on PATH")
            for name, path in tools.items()
        },
        "symbol_path": os.environ.get("_NT_SYMBOL_PATH") or Unknown("_NT_SYMBOL_PATH is unset"),
        "output_directory": str(output),
        "existing_parent_writable_hint": nearest.is_dir() and os.access(nearest, os.W_OK),
        "privilege": "Runs with caller permissions. No elevation is attempted.",
    }


def RunTool(command, outfile, log, timeout):
    deadline = time.monotonic() + timeout
    with log.open("w", encoding="utf-8") as stream:
        child = subprocess.Popen(command, stdout=stream, stderr=subprocess.STDOUT, creationflags=kHidden)
        try:
            last = None
            while time.monotonic() < deadline:
                code = child.poll()
                if code is not None and code != 0:
                    raise OSError(f"VMMap exited with code {code}. See {log.name}.")
                size = outfile.stat().st_size if outfile.is_file() else 0
                if code == 0 and size and size == last:
                    return
                last = size
                time.sleep(0.1)
            raise TimeoutError(f"VMMap output missing, empty or incomplete after {timeout}s. Check its EULA and target access. See {log.name}.")
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()


def Measure(name, value, source, evidence, domain="os_process", scope="process", line=None, unit="bytes"):
    if value is not None and unit in ("bytes", "count"):
        if not re.fullmatch(r"0|[1-9]\d*", str(value)) or int(value) >= 2 ** 64:
            raise ValueError(f"Invalid unsigned 64-bit {unit} metric: {value!r}")
        value = str(value)
    return {
        "id": f"{domain}.{scope}.{name}", "domain": domain, "metric": name, "scope": scope,
        "unit": unit, "value": value, "availability": "available" if value is not None else "unavailable",
        "reason": None if value is not None else "Counter absent from source", "source": source,
        "evidence_id": evidence, "line": line, "confidence": "exact" if value is not None else "unknown",
    }


def VmmapMetrics(data):
    metrics = []
    categories = data["categories"]
    for category, row in categories.items():
        scope = re.sub(r"[^a-z0-9]+", "_", category.lower()).strip("_")
        domain = "os_process" if category == "Total" else "os_region"
        for name, value in row["bytes"].items():
            metrics.append(Measure(name, value, "vmmap", "vmmap_csv", domain, "process" if category == "Total" else scope, row["line"]))
    if split := WriteCombine(data):
        totals, remainder, lines = split
        for scope, bucket in (("write_combine", totals), ("private_data_other", remainder)):
            for name, value in bucket.items():
                metric = Measure(name, value, "vmmap", "vmmap_csv", "os_region", scope)
                metric["parent_scope"] = "private_data"
                metric["lines"] = lines
                metrics.append(metric)
    else:
        for name in ("commit", "private_commit", "working_set"):
            metric = Measure(name, None, "vmmap", "vmmap_csv", "os_region", "write_combine")
            metric["reason"] = "No usable WriteCombine detail rows in source"
            metrics.append(metric)
    return metrics


def Snapshot(run_id, identity, collection, metrics, tables):
    data = {
        "schema_version": 1, "run_id": run_id, "snapshot_id": "s001", "process": identity,
        "collection": collection, "metrics": metrics, "tables": tables,
    }
    ValidateSnapshot(data)
    return data


def ValidateSnapshot(snapshot):
    if not isinstance(snapshot, dict) or snapshot.get("schema_version") != 1 or not snapshot.get("run_id") or not snapshot.get("snapshot_id"):
        raise ValueError("Invalid snapshot version or identity")
    identity = snapshot["process"]
    if type(identity.get("pid")) is not int or not 0 < identity["pid"] < 2 ** 32:
        raise ValueError("Invalid snapshot PID")
    collection = snapshot["collection"]
    if collection["level"] not in (0, 1, 2, 3) or collection["mode"] not in ("live", "imported"):
        raise ValueError("Unsupported snapshot collection mode or level")
    for value in (identity["creation_time_utc"], collection["start_utc"], collection["end_utc"]):
        if isinstance(value, str):
            if datetime.fromisoformat(value).tzinfo is None:
                raise ValueError("Snapshot timestamps must include a timezone")
        elif not MappingUnknown(value) or collection["mode"] == "live":
            raise ValueError("Missing timestamp requires legacy provenance and a reason")
    for value in (identity["exe_path"], identity["exe_sha256"]):
        if not (isinstance(value, str) and value and value != "<actual>") and not MappingUnknown(value):
            raise ValueError("Missing executable identity requires a reason")
    visited = set()
    for metric in snapshot["metrics"]:
        tag, value = metric["id"], metric["value"]
        if tag in visited or not metric["evidence_id"]:
            raise ValueError("Metric IDs must be unique and include an evidence reference")
        visited.add(tag)
        if value is None:
            if metric["availability"] == "available" or not metric["reason"]:
                raise ValueError("Null metric requires a reason and unavailable or partial status")
        elif metric["unit"] in ("bytes", "count"):
            if not isinstance(value, str) or not re.fullmatch(r"0|[1-9]\d*", value) or int(value) >= 2 ** 64:
                raise ValueError("Byte/count metrics must be unsigned 64-bit decimal strings")


def MappingUnknown(value):
    return isinstance(value, dict) and "value" in value and value["value"] is None and bool(value.get("reason"))


def SameSample(left, right):
    left_process, right_process = left["process"], right["process"]
    return bool(isinstance(left_process.get("creation_time_utc"), str) and left["run_id"] == right["run_id"]
                and left["snapshot_id"] == right["snapshot_id"] and left["collection"] == right["collection"]
                and all(left_process.get(key) == right_process.get(key) for key in ("pid", "creation_time_utc", "exe_path")))


def Artifact(run, index, rel, external_path=None):
    target = external_path if external_path is not None else (run / rel)
    entry = {"id": index, "path": rel, "sha256": Identity(target), "length_bytes": str(target.stat().st_size)}
    if external_path is not None:
        entry["external_source"] = True
    return entry


def SaveVmmap(run, data, manifest):
    manifest["evidence"].append(Artifact(run, "vmmap_csv", "raw/vmmap.csv"))
    WriteText(run / "regions.jsonl", "".join(json.dumps(region, ensure_ascii=False) + "\n" for region in data["regions"]))
    return VmmapMetrics(data), {"regions": {"path": "regions.jsonl", "rows": len(data["regions"]), "source_evidence_id": "vmmap_csv",
                                           "partition": "allocation parent or its children, never both", "coverage": DetailCoverage(data)}}


def ProcessIdentity(sample):
    identity = {key: sample[key] for key in ("pid", "creation_time_utc", "exe_path")}
    try:
        identity["exe_sha256"] = Identity(Path(identity["exe_path"]))
    except OSError:
        identity["exe_sha256"] = Unknown("Executable unavailable for hashing")
    return identity


def _RecordTool(manifest, name, path):
    if path:
        manifest["tools"][name] = {"path": str(path), "version": ToolVersions([path]).get(str(path)) or Unknown("File version unavailable")}


def _CaptureHeapLive(args, run, manifest, initial_sample, identity, start_utc, instrumentation):
    umdh = LocateUmdh(args.umdh)
    if umdh is None:
        raise DependencyBlocked("umdh.exe not found. Set --umdh or MEMORYDIAG_UMDH.")
    _RecordTool(manifest, "umdh", umdh)
    cdb = None
    if args.freeze:
        if not args.authorize_freeze:
            raise DependencyBlocked("Frozen heap dump requires --authorize-freeze.")
        cdb = LocateCdb(args.cdb)
        if cdb is None:
            raise DependencyBlocked("cdb.exe not found. Set --cdb or MEMORYDIAG_CDB.")
        _RecordTool(manifest, "cdb", cdb)

    sym_paths = [p for p in (args.symbol_path or []) if p]
    extra_dirs = [Path(identity["exe_path"]).parent] if isinstance(identity.get("exe_path"), str) else []
    notes = []

    if args.freeze:
        before_path = run / "raw/before-dump.umdh.txt"
        before_res = RunUmdh(umdh, initial_sample["pid"], identity, before_path, run / "logs/umdh-before.log",
                             timeout=args.timeout, symbol_path=";".join(sym_paths) if sym_paths else None,
                             allow_no_ust=True)
        if before_res["ust_stacks_present"]:
            manifest["evidence"].append(Artifact(run, "umdh_before", "raw/before-dump.umdh.txt"))
        else:
            before_path = None
        dump_path = run / "raw/target.dmp"
        dump_res = RunFrozenDump(cdb, initial_sample["pid"], identity, dump_path, run / "logs/cdb-dump.log",
                                 timeout=args.timeout, symbol_path=";".join(sym_paths) if sym_paths else None,
                                 authorize_freeze=args.authorize_freeze)
        manifest["evidence"].append(Artifact(run, "target_dmp", "raw/target.dmp"))
        after_path = None
        if before_path is not None:
            after_path = run / "raw/after-dump.umdh.txt"
            after_res = RunUmdh(umdh, initial_sample["pid"], identity, after_path, run / "logs/umdh-after.log",
                                timeout=args.timeout, symbol_path=";".join(sym_paths) if sym_paths else None,
                                allow_no_ust=True)
            if after_res["ust_stacks_present"]:
                manifest["evidence"].append(Artifact(run, "umdh_after", "raw/after-dump.umdh.txt"))
            else:
                after_path = None
        manifest["freeze_audit"] = dump_res
        from analysis.heap_accounting import ParseUmdh
        if args.heap_base is not None:
            heap_bases = [args.heap_base]
        elif before_path is not None:
            heap_bases = sorted(ParseUmdh(before_path)["heaps"])
        else:
            # Discover heaps directly from the dump when UMDH had no UST stacks.
            probe_walk = run / "raw/cdb-summary.txt"
            RunOfflineHeapWalk(cdb, dump_path, [], probe_walk, timeout=args.timeout,
                               symbol_path=";".join(sym_paths) if sym_paths else None)
            manifest["evidence"].append(Artifact(run, "heap_summary", "raw/cdb-summary.txt"))
            from analysis.heap_accounting import kHeapSummaryRe
            heap_bases = [int(m.group(1), 16) for line in probe_walk.read_text(encoding="utf-8-sig", errors="replace").splitlines()
                          if (m := kHeapSummaryRe.match(line))]
            heap_bases = heap_bases[:1]  # Walk the primary process heap when no UMDH stack filter exists.
        if not heap_bases:
            raise ValueError("No heaps discovered to walk in the minidump")
        walk_paths = []
        walk_ev_ids = []
        for idx, hbase in enumerate(heap_bases, 1):
            wname = "cdb-full-walk.txt" if len(heap_bases) == 1 else f"cdb-walk-{idx}.txt"
            wpath = run / "raw" / wname
            RunOfflineHeapWalk(cdb, dump_path, [hbase], wpath, timeout=args.timeout,
                               symbol_path=";".join(sym_paths) if sym_paths else None)
            ev_id = f"heap_walk_{idx}"
            manifest["evidence"].append(Artifact(run, ev_id, f"raw/{wname}"))
            walk_paths.append((wpath, hbase))
            walk_ev_ids.append(ev_id)
        notes.append("Non-invasive CDB dump froze target threads during .dump /ma; target resumed and verified alive.")
        if not before_res["ust_stacks_present"]:
            notes.append("Target process lacked startup UST stacks; frozen blocks remain in denominator as missing_stack.")
        heap_res = AnalyzeHeapArtifacts(
            run_dir=run, run_id=manifest["run_id"], snapshot_id="s001",
            umdh_before_path=before_path, umdh_after_path=after_path,
            frozen_walk_paths=walk_paths, dmp_path=dump_path,
            heap_base=args.heap_base, rules_path=args.rules,
            symbol_paths=sym_paths, extra_dirs=extra_dirs,
            llvm_symbolizer=args.llvm_symbolizer, llvm_pdbutil=args.llvm_pdbutil,
            offline=args.offline, walk_evidence_id=walk_ev_ids, capture_notes=notes,
        )
        instrumentation.extend(["UMDH", "CDB_FrozenDump"])
    else:
        umdh_path = run / "raw/heap.umdh.txt"
        umdh_res = RunUmdh(umdh, initial_sample["pid"], identity, umdh_path, run / "logs/umdh.log",
                           timeout=args.timeout, symbol_path=";".join(sym_paths) if sym_paths else None)
        manifest["evidence"].append(Artifact(run, "umdh_txt", "raw/heap.umdh.txt"))
        if not umdh_res["ust_stacks_present"]:
            notes.append("Target process did not have UST active; UMDH recorded no allocation stacks.")
        heap_res = AnalyzeHeapArtifacts(
            run_dir=run, run_id=manifest["run_id"], snapshot_id="s001",
            umdh_before_path=umdh_path, rules_path=args.rules,
            symbol_paths=sym_paths, extra_dirs=extra_dirs,
            llvm_symbolizer=args.llvm_symbolizer, llvm_pdbutil=args.llvm_pdbutil,
            offline=args.offline, umdh_evidence_id="umdh_txt", capture_notes=notes,
        )
        instrumentation.append("UMDH")
    return heap_res


def _CaptureVirtualMemorySnapshot(args, run, manifest, initial, identity, start, process_metrics, tables):
    scan = ScanVirtualMemory(args.pid, identity=initial, evidence_id="vad_scan")
    WriteJson(run / "raw/vad_scan.json", scan)
    manifest["evidence"].append(Artifact(run, "vad_scan", "raw/vad_scan.json"))
    manifest["host"]["gpu_adapters"] = QueryDisplayAdapters()
    regions = scan["regions"]
    if args.target == "writecombine":
        regions = [r for r in regions if r["is_write_combine"]]
    elif args.target == "private-rw":
        regions = [r for r in regions if r["type"] == "private" and r["protection"] == "Read/Write"]
    else:
        regions = [r for r in regions if r["type"] == "private" or r["state"] == "reserve"]
    attribution = AttributeVirtualMemoryRegions(
        identity, regions, events=(), replay_depth="snapshot_only",
    )
    vm_metrics, vm_tables = FinalizeVirtualMemoryRun(run, attribution, "VirtualQueryEx", "vad_scan", scope=args.target.replace("-", "_"))
    tables.update(vm_tables)
    manifest["partial_reason"] = "Snapshot-only L3 capture records region state/WS without historical allocation events"
    return Snapshot(
        manifest["run_id"], identity,
        {
            "mode": "live", "level": 3, "start_utc": start, "end_utc": UtcNow(),
            "frame_id": Unknown("External collector has no engine frame ID"),
            "consistency": "non_atomic", "instrumentation": ["VirtualQueryEx", "QueryWorkingSetEx"],
        },
        process_metrics + vm_metrics, tables,
    )


def Capture(args, run, manifest):
    if args.level == 2 and getattr(args, "target", "heap") != "heap":
        raise ValueError("--level 2 currently supports only --target heap")
    if args.level == 3 and getattr(args, "target", "virtual-memory") not in ("virtual-memory", "writecombine", "private-rw"):
        raise ValueError("--level 3 supports --target virtual-memory, writecombine, or private-rw")
    tool = LocateVmmap(args.vmmap) if args.level == 1 else None
    if args.level == 1 and tool is None:
        raise DependencyBlocked("VMMap not found. Set --vmmap or MEMORYDIAG_VMMAP, or use --level 0.")
    start = UtcNow()
    sample = initial = ReadProcess(args.pid)
    samples = [sample]
    deadline = time.monotonic() + (args.duration_sec or 0)
    while args.interval_ms is not None and time.monotonic() + args.interval_ms / 1000 <= deadline:
        time.sleep(args.interval_ms / 1000)
        sample = ReadProcess(args.pid)
        VerifyProcess(initial, sample)
        samples.append(sample)
    WriteJson(run / "raw/process.json", samples)
    manifest["evidence"].append(Artifact(run, "process_json", "raw/process.json"))
    manifest["process"] = identity = ProcessIdentity(sample)
    process_metrics = [Measure(name, value, "GetProcessMemoryInfo", "process_json", scope="counter_sample")
                       for name, value in sample["bytes"].items()]
    tables = {"process_samples": {"path": "raw/process.json", "rows": len(samples), "source_evidence_id": "process_json"}}
    metrics = process_metrics
    instrumentation = []

    if args.level == 3:
        return _CaptureVirtualMemorySnapshot(args, run, manifest, initial, identity, start, process_metrics, tables)

    if args.level == 2:
        heap_res = _CaptureHeapLive(args, run, manifest, initial, identity, start, instrumentation)
        metrics = process_metrics + heap_res["metrics"]
        tables.update(heap_res["tables"])
        if not heap_res["ust_stacks_present"] or heap_res["accounting"]["anomalies"]:
            manifest["partial_reason"] = "Missing UST stacks or heap accounting anomalies"
        return Snapshot(
            manifest["run_id"], identity,
            {
                "mode": "live", "level": 2, "start_utc": start, "end_utc": UtcNow(),
                "frame_id": Unknown("External collector has no engine frame ID"),
                "consistency": heap_res["consistency"], "instrumentation": instrumentation,
            },
            metrics, tables,
        )

    if tool:
        _RecordTool(manifest, "vmmap", tool)
        partial = run / "raw/vmmap.partial.csv"
        command = [str(tool), "-p", str(args.pid), str(partial)]
        manifest["collector_argv"] = command
        WriteJson(run / "manifest.json", manifest)
        RunTool(command, partial, run / "logs/vmmap.log", args.timeout)
        VerifyProcess(initial, ReadProcess(args.pid))
        data = DecodeVmmap(partial)
        if data["pid"] != args.pid:
            raise ValueError(f"VMMap captured PID {data['pid']} instead of {args.pid}")
        if DetailCoverage(data)["availability"] != "available":
            raise ValueError("VMMap commit or working-set detail does not reconcile with the summary. Provisional CSV retained.")
        partial.replace(run / "raw/vmmap.csv")
        vmmap_metrics, vmmap_tables = SaveVmmap(run, data, manifest)
        metrics = process_metrics + vmmap_metrics
        tables.update(vmmap_tables)
        instrumentation.append("VMMap")
    engine_telemetry = _AttachEngineTelemetry(args, run, manifest, export_inventory=(args.level == 1))
    frame_id = Unknown("External collector has no engine frame ID")
    if isinstance(engine_telemetry.get("stats"), dict) and engine_telemetry["stats"].get("frame") is not None:
        frame_id = str(engine_telemetry["stats"]["frame"])
    return Snapshot(manifest["run_id"], identity, {"mode": "live", "level": args.level, "start_utc": start, "end_utc": UtcNow(),
                                                  "frame_id": frame_id, "consistency": "non_atomic",
                                                  "instrumentation": instrumentation}, metrics, tables)


def _ResolveEnginePipe(args):
    pipe_name = getattr(args, "pipe_name", None)
    session_file = getattr(args, "session_file", None)
    if pipe_name:
        return pipe_name
    discovered, _ = DiscoverSessionPipe(session_file)
    return discovered


def _AttachEngineTelemetry(args, run, manifest, export_inventory=False):
    pipe_name = _ResolveEnginePipe(args)
    if not pipe_name:
        if getattr(args, "pipe_name", None) or getattr(args, "session_file", None):
            manifest["engine_telemetry"] = {"connected": False, "reason": "Engine session pipe not found"}
        return {}
    stats_resp = InvokeAutomationPipe(pipe_name, "memory.stats", {"include_gpu": True})
    telemetry = {"connected": stats_resp["connected"], "reason": stats_resp["reason"], "pipe_name": pipe_name}
    if stats_resp["connected"] and isinstance(stats_resp.get("result"), dict):
        stats_path = run / "raw/engine_stats.json"
        WriteJson(stats_path, stats_resp["result"])
        manifest["evidence"].append(Artifact(run, "engine_stats_json", "raw/engine_stats.json"))
        telemetry["stats"] = stats_resp["result"]
        if export_inventory:
            inv_path = (run / "raw/engine_inventory.json").resolve()
            snap_resp = InvokeAutomationPipe(pipe_name, "memory.snapshot", {"include_gpu": True}, timeout_ms=5000)
            snapshot_id = None
            if snap_resp["connected"] and isinstance(snap_resp.get("result"), dict):
                snapshot_id = snap_resp["result"].get("snapshot_id")

            all_gpu_resources = []
            last_inv_payload = None
            offset = 0
            page_limit = 512
            inv_error = None
            for _ in range(64):
                req_args = {"domain": "gpu_resource", "max_entries": page_limit, "offset": offset, "include_retiring": True}
                if snapshot_id:
                    req_args["snapshot_id"] = snapshot_id
                inv_resp = InvokeAutomationPipe(pipe_name, "memory.inventory", req_args, timeout_ms=5000)
                if not inv_resp["connected"] or not isinstance(inv_resp.get("result"), dict):
                    inv_error = inv_resp.get("reason") or "memory.inventory failed"
                    break
                page = inv_resp["result"]
                if "gpu_resources" not in page and page.get("exported") and page.get("output_path"):
                    last_inv_payload = page
                    break
                last_inv_payload = page
                if not snapshot_id:
                    snapshot_id = page.get("snapshot_id")
                rows = page.get("gpu_resources") or []
                all_gpu_resources.extend(rows)
                pagination = page.get("pagination") or {}
                if not pagination.get("has_more"):
                    break
                next_off = pagination.get("next_offset")
                if next_off is None or int(next_off) <= offset:
                    break
                offset = int(next_off)

            if last_inv_payload is not None and inv_error is None:
                if "gpu_resources" in last_inv_payload:
                    summary = dict(last_inv_payload.get("summary") or {})
                    summary["returned_count"] = len(all_gpu_resources)
                    total_count = int(summary.get("total_count") or len(all_gpu_resources))
                    summary["truncated"] = len(all_gpu_resources) < total_count
                    assembled = {
                        "snapshot_id": snapshot_id,
                        "frame": last_inv_payload.get("frame"),
                        "time_sec": last_inv_payload.get("time_sec"),
                        "build_config": last_inv_payload.get("build_config"),
                        "summary": summary,
                        "gpu_memory": last_inv_payload.get("gpu_memory"),
                        "gpu_resources": all_gpu_resources,
                    }
                    WriteJson(inv_path, assembled)
                if inv_path.is_file():
                    manifest["evidence"].append(Artifact(run, "engine_inventory_json", "raw/engine_inventory.json"))
                    telemetry["inventory_export"] = {
                        "snapshot_id": snapshot_id,
                        "returned_count": len(all_gpu_resources),
                        "summary": last_inv_payload.get("summary"),
                    }
                else:
                    telemetry["inventory_reason"] = "Inventory payload did not materialize raw/engine_inventory.json"
            else:
                telemetry["inventory_reason"] = inv_error or snap_resp.get("reason")
    manifest["engine_telemetry"] = {k: v for k, v in telemetry.items() if k != "stats"}
    return telemetry


def _ResolveRunTarget(args):
    if args.exe:
        return [str(args.exe.resolve()), *(args.args or []), *(getattr(args, "target_arg", None) or [])]
    if not args.case:
        raise ValueError("Supply --exe or --case for run")
    cases_path = args.cases_file or (kRepoRoot / "Test/E2eBenchmarkCases.json")
    if not cases_path.is_file():
        raise FileNotFoundError(f"Cases file not found: {cases_path}")
    cases = ReadJson(cases_path).get("cases", {})
    if args.case not in cases:
        raise ValueError(f"Unknown case_id {args.case!r} in {cases_path}")
    case_cfg = cases[args.case]
    host = case_cfg.get("host", "Editor")
    if host == "Editor":
        exe = kRepoRoot / "artifacts/out/editor/bin/x64/debug/Editor.exe"
    elif host == "Player":
        exe = kRepoRoot / "artifacts/out/player/bin/x64/debug/Player.exe"
    else:
        raise ValueError(f"Unsupported case host {host!r}")
    if not exe.is_file():
        raise DependencyBlocked(f"Target binary for case {args.case!r} not found at {exe}. Build Debug first or pass --exe.")
    cmd = [str(exe)]
    if getattr(args, "project", None):
        cmd.append(str(args.project))
    scene = getattr(args, "scene", None) or case_cfg.get("scene")
    if scene:
        cmd.extend(["--scene", scene])
    return cmd


def _RunOwnedVirtualMemory(args, run, manifest, target_cmd, start):
    manifest["host"]["gpu_adapters"] = QueryDisplayAdapters()
    cdb = LocateCdb(args.cdb)
    if cdb is None:
        raise DependencyBlocked("cdb.exe is required for owned L3 virtual-memory/WDDM runs.")
    _RecordTool(manifest, "cdb", cdb)
    etw_session = None
    if getattr(args, "etw", False):
        etw_session = f"AiluMemDiag_{os.getpid()}_{manifest['run_id'][:8]}"
        manifest["etw"] = ProbeEtwSessionCapability(etw_session, run / "raw/etw.etl")
    try:
        cache_root = Path(os.environ.get("MEMORYDIAG_TEST_TMP") or (run / "probe"))
        probe_dll = BuildVadProbeDll(cache_root)
        mode = "all_private" if args.target == "virtual-memory" else args.target.replace("-", "_")
        include_virtual = args.target == "virtual-memory"
        include_wddm = args.target in ("virtual-memory", "writecombine", "private-rw")
        trace_log = run / "raw/trace.log"
        trace_res = RunVadCdbLaunchTrace(
            cdb_path=cdb, target_cmd=target_cmd, trace_log_path=trace_log,
            script_path=run / "logs/trace.cdb", probe_dll=probe_dll,
            mode=mode, include_virtual=include_virtual, include_wddm=include_wddm,
            ready_file=args.ready_file, settle_sec=args.ready_delay_sec, timeout=args.timeout,
            symbol_path=";".join(args.symbol_path) if args.symbol_path else "",
            env={"TRACY_NO_DBGHELP_INIT_LOAD": "1"},
        )
        manifest["cleanup"] = trace_res["cleanup"]
        identity = ProcessIdentity(trace_res["process"])
        manifest["process"] = identity
        proc_sample = trace_res["process_counters"]
        WriteJson(run / "raw/process.json", [proc_sample])
        manifest["evidence"].append(Artifact(run, "process_json", "raw/process.json"))
        process_metrics = [Measure(name, value, "GetProcessMemoryInfo", "process_json", scope="counter_sample")
                           for name, value in proc_sample["bytes"].items()]
        WriteJson(run / "raw/vad_scan.json", trace_res["scan"])
        manifest["evidence"].append(Artifact(run, "vad_scan", "raw/vad_scan.json"))
        manifest["evidence"].append(Artifact(run, "vad_trace_log", "raw/trace.log"))

        regions = trace_res["scan"]["regions"]
        if args.target == "writecombine":
            regions = [r for r in regions if r["is_write_combine"]]
        elif args.target == "private-rw":
            regions = [r for r in regions if r["type"] == "private" and r["protection"] == "Read/Write"]
        else:
            regions = [r for r in regions if r["type"] == "private" or r["state"] == "reserve"]

        parsed = ParseVadProbeTrace(trace_log)
        attribution = AttributeVirtualMemoryRegions(
            identity, regions, parsed["events"], pointers=parsed["pointers"],
            lost_events=parsed["lost_events"], replay_depth="raw_events",
        )
        vm_metrics, vm_tables = FinalizeVirtualMemoryRun(run, attribution, "vad_probe", "vad_scan", scope=args.target.replace("-", "_"))
        vm_tables["process_samples"] = {"path": "raw/process.json", "rows": 1, "source_evidence_id": "process_json"}
        if parsed["lost_events"] > 0 or not trace_res["scan"]["ws_available"]:
            manifest["partial_reason"] = "Lost trace events or unavailable working set"
        return Snapshot(
            manifest["run_id"], identity,
            {
                "mode": "live", "level": 3, "start_utc": start, "end_utc": UtcNow(),
                "frame_id": Unknown("External collector has no engine frame ID"),
                "consistency": "trace_window",
                "instrumentation": ["CDB", "vad_probe", "VirtualQueryEx", "QueryWorkingSetEx"],
            },
            process_metrics + vm_metrics, vm_tables,
        )
    finally:
        if etw_session is not None:
            manifest["etw_cleanup"] = StopEtwSession(etw_session)


def RunOwned(args, run, manifest):
    target_cmd = _ResolveRunTarget(args)
    if args.case:
        manifest["workload"] = {"case_id": args.case, "case_version": "2", "scene_fingerprint": Unknown("External run")}
    start = UtcNow()
    if args.level == 3:
        if args.target not in ("virtual-memory", "writecombine", "private-rw"):
            raise ValueError("--level 3 run requires --target virtual-memory, writecombine, or private-rw")
        return _RunOwnedVirtualMemory(args, run, manifest, target_cmd, start)
    if args.level != 2 or args.target != "heap":
        raise ValueError("run currently supports --level 2 --target heap or --level 3 --target virtual-memory|writecombine|private-rw")
    cdb = LocateCdb(args.cdb)
    umdh = LocateUmdh(args.umdh)
    if cdb is None or umdh is None:
        raise DependencyBlocked("cdb.exe and umdh.exe are required for owned L2 heap runs.")
    _RecordTool(manifest, "cdb", cdb)
    _RecordTool(manifest, "umdh", umdh)
    launch_env = {"TRACY_NO_DBGHELP_INIT_LOAD": "1"}
    launch = LaunchWithUst(cdb, target_cmd, run / "logs/cdb-launch.log", timeout=args.timeout, env=launch_env,
                           ready_file=args.ready_file, ready_delay_sec=args.ready_delay_sec)
    manifest["evidence"].append(Artifact(run, "cdb_launch_log", "logs/cdb-launch.log"))
    identity = ProcessIdentity(launch["identity"])
    manifest["process"] = identity
    try:
        sample = ReadProcess(launch["pid"])
        VerifyProcess(launch["identity"], sample)
        WriteJson(run / "raw/process.json", [sample])
        manifest["evidence"].append(Artifact(run, "process_json", "raw/process.json"))
        process_metrics = [Measure(name, value, "GetProcessMemoryInfo", "process_json", scope="counter_sample")
                           for name, value in sample["bytes"].items()]
        tables = {"process_samples": {"path": "raw/process.json", "rows": 1, "source_evidence_id": "process_json"}}
        instrumentation = ["CDB_UST"]
        heap_res = _CaptureHeapLive(args, run, manifest, sample, identity, start, instrumentation)
        tables.update(heap_res["tables"])
        if not heap_res["ust_stacks_present"] or heap_res["accounting"]["anomalies"]:
            manifest["partial_reason"] = "Missing UST stacks or heap accounting anomalies"
        return Snapshot(
            manifest["run_id"], identity,
            {
                "mode": "live", "level": 2, "start_utc": start, "end_utc": UtcNow(),
                "frame_id": Unknown("External collector has no engine frame ID"),
                "consistency": heap_res["consistency"], "instrumentation": instrumentation,
            },
            process_metrics + heap_res["metrics"], tables,
        )
    finally:
        if not args.keep_alive:
            manifest["cleanup"] = StopOwnedProcess(launch["identity"])


def _StageSmallInput(source, dest):
    dest.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, dest)


def _ImportHeap(args, run, manifest, legacy, source_dir, umdh_before, umdh_after=None, walk_path=None, dmp_path=None, adj_vmmap=None):
    from analysis.heap_accounting import ParseUmdh
    parsed_umdh = ParseUmdh(umdh_before)
    if parsed_umdh["pid"] is None:
        raise ValueError(f"UMDH file missing PID header: {umdh_before}")
    supplied = legacy.get("process", {})
    if supplied.get("pid") not in (None, parsed_umdh["pid"]):
        raise ValueError(f"Historical manifest PID {supplied.get('pid')} differs from UMDH PID {parsed_umdh['pid']}")
    if adj_vmmap is not None:
        vm = DecodeVmmap(adj_vmmap)
        if vm["pid"] != parsed_umdh["pid"]:
            raise ValueError(f"Adjacent VMMap PID {vm['pid']} differs from UMDH PID {parsed_umdh['pid']}")

    reason = "Historical evidence does not provide this identity field"
    identity = {"pid": parsed_umdh["pid"], **{key: supplied.get(key) or Unknown(reason) for key in ("creation_time_utc", "exe_path", "exe_sha256")}}
    if args.manifest:
        _StageSmallInput(args.manifest, run / "raw/import-manifest.json")
        manifest["evidence"].append(Artifact(run, "source_manifest", "raw/import-manifest.json"))

    _StageSmallInput(umdh_before, run / "raw/before-dump.umdh.txt")
    manifest["evidence"].append(Artifact(run, "umdh_before", "raw/before-dump.umdh.txt"))
    staged_after = None
    if umdh_after:
        staged_after = run / "raw/after-dump.umdh.txt"
        _StageSmallInput(umdh_after, staged_after)
        manifest["evidence"].append(Artifact(run, "umdh_after", "raw/after-dump.umdh.txt"))

    walk_paths = None
    instrumentation = ["UMDH"]
    if walk_path:
        staged_walk = run / "raw/cdb-full-walk.txt"
        _StageSmallInput(walk_path, staged_walk)
        manifest["evidence"].append(Artifact(run, "heap_walk", "raw/cdb-full-walk.txt"))
        walk_paths = [staged_walk]
        instrumentation.append("CDB_FrozenWalk")

    if dmp_path:
        if dmp_path.stat().st_size > kLargeArtifactCopyThreshold:
            manifest["evidence"].append(Artifact(run, "target_dmp", str(dmp_path.resolve()), external_path=dmp_path))
        else:
            _StageSmallInput(dmp_path, run / "raw" / dmp_path.name)
            manifest["evidence"].append(Artifact(run, "target_dmp", f"raw/{dmp_path.name}"))
        instrumentation.append("Minidump")

    staged_vmmap = None
    if adj_vmmap:
        staged_vmmap = run / "raw/adjacent.vmmap.csv"
        _StageSmallInput(adj_vmmap, staged_vmmap)
        manifest["evidence"].append(Artifact(run, "adjacent_vmmap_csv", "raw/adjacent.vmmap.csv"))

    extra_dirs = list(getattr(args, "symbol_images", None) or ())
    if source_dir is not None:
        for cand in (source_dir / "runtime", source_dir.parent / "runtime", source_dir.parent.parent / "symbol-images"):
            if cand.is_dir():
                extra_dirs.append(cand)

    heap_res = AnalyzeHeapArtifacts(
        run_dir=run, run_id=manifest["run_id"], snapshot_id="s001",
        umdh_before_path=run / "raw/before-dump.umdh.txt",
        umdh_after_path=staged_after,
        frozen_walk_paths=walk_paths,
        dmp_path=dmp_path,
        adjacent_vmmap_path=staged_vmmap,
        heap_base=getattr(args, "heap_base", None),
        rules_path=getattr(args, "rules", None),
        symbol_paths=getattr(args, "symbol_path", None) or (),
        extra_dirs=extra_dirs,
        llvm_symbolizer=getattr(args, "llvm_symbolizer", None),
        llvm_pdbutil=getattr(args, "llvm_pdbutil", None),
        offline=getattr(args, "offline", True),
        umdh_evidence_id="umdh_before",
        walk_evidence_id="heap_walk",
    )

    collection = {"mode": "imported", "level": 2, "consistency": heap_res["consistency"], "instrumentation": instrumentation}
    for key in ("start_utc", "end_utc", "frame_id"):
        value = legacy.get("collection", {}).get(key)
        collection[key] = (str(value) if type(value) is int and key == "frame_id" else value) if value is not None else Unknown(reason)
    manifest.update({
        "process": identity, "source_path": str(args.input.resolve()),
        "source_run_id": legacy.get("run_id") or Unknown(reason),
        "legacy_identity": not isinstance(identity["creation_time_utc"], str),
        "build": legacy.get("build") or manifest["build"],
        "workload": legacy.get("workload") or manifest["workload"],
    })
    if not heap_res["ust_stacks_present"] or heap_res["accounting"]["anomalies"]:
        manifest["partial_reason"] = "Missing UST stacks or heap accounting anomalies"
    return Snapshot(manifest["run_id"], identity, collection, heap_res["metrics"], heap_res["tables"])


def _ImportVirtualMemory(args, run, manifest, legacy, folder=None, csv_only=None):
    reason = "Historical evidence does not provide this identity field"
    supplied = legacy.get("process", {})
    if args.manifest:
        _StageSmallInput(args.manifest, run / "raw/import-manifest.json")
        manifest["evidence"].append(Artifact(run, "source_manifest", "raw/import-manifest.json"))

    if csv_only is not None:
        _StageSmallInput(csv_only, run / "raw" / csv_only.name)
        manifest["evidence"].append(Artifact(run, "derived_origins_csv", f"raw/{csv_only.name}"))
        pid = supplied.get("pid")
        if pid is None:
            raise ValueError("Derived origin CSV import requires --manifest with process.pid")
        identity = {"pid": pid, **{key: supplied.get(key) or Unknown(reason) for key in ("creation_time_utc", "exe_path", "exe_sha256")}}
        attribution = ImportDerivedOriginCsv(run / "raw" / csv_only.name, pid=pid, evidence_id="derived_origins_csv")
        metrics, tables = FinalizeVirtualMemoryRun(run, attribution, "derived_origin_csv", "derived_origins_csv", scope="derived_origins")
        collection = {"mode": "imported", "level": 3, "consistency": "trace_window", "instrumentation": ["DerivedOriginCSV"]}
        manifest["partial_reason"] = "Derived-only CSV replay without raw trace events"
    else:
        is_private_rw = (folder / "target-commit-origins.csv").is_file()
        _StageSmallInput(folder / "same-pid.vmmap.csv", run / "raw/same-pid.vmmap.csv")
        _StageSmallInput(folder / "capture.json", run / "raw/capture.json")
        _StageSmallInput(folder / "trace.log", run / "raw/trace.log")
        manifest["evidence"].append(Artifact(run, "vmmap_csv", "raw/same-pid.vmmap.csv"))
        manifest["evidence"].append(Artifact(run, "capture_json", "raw/capture.json"))
        manifest["evidence"].append(Artifact(run, "vad_trace_log", "raw/trace.log"))
        if is_private_rw:
            _StageSmallInput(folder / "target-commit-origins.csv", run / "raw/target-commit-origins.csv")
            manifest["evidence"].append(Artifact(run, "target_origins_csv", "raw/target-commit-origins.csv"))
            vmmap_data, capture_meta, attribution = ReplayHistoricalPrivateRw(folder, vmmap_evidence_id="vmmap_csv")
            scope = "private_rw"
        else:
            if (folder / "region-origins.csv").is_file():
                _StageSmallInput(folder / "region-origins.csv", run / "raw/region-origins.csv")
                manifest["evidence"].append(Artifact(run, "region_origins_csv", "raw/region-origins.csv"))
            vmmap_data, capture_meta, attribution = ReplayHistoricalWriteCombine(folder, vmmap_evidence_id="vmmap_csv")
            scope = "writecombine"
        pid = vmmap_data["pid"]
        if supplied.get("pid") not in (None, pid):
            raise ValueError(f"Historical manifest PID {supplied.get('pid')} differs from VMMap PID {pid}")
        created = supplied.get("creation_time_utc") or capture_meta.get("Started") or Unknown(reason)
        identity = {
            "pid": pid,
            "creation_time_utc": created,
            "exe_path": supplied.get("exe_path") or Unknown(reason),
            "exe_sha256": supplied.get("exe_sha256") or Unknown(reason),
        }
        metrics, tables = FinalizeVirtualMemoryRun(run, attribution, "cdb_vad_probe", "vmmap_csv", scope=scope)
        collection = {"mode": "imported", "level": 3, "consistency": "trace_window", "instrumentation": ["VMMap", "CDB_wcprobe"]}

    for key in ("start_utc", "end_utc", "frame_id"):
        value = legacy.get("collection", {}).get(key)
        collection[key] = (str(value) if type(value) is int and key == "frame_id" else value) if value is not None else Unknown(reason)
    manifest.update({
        "process": identity, "source_path": str(args.input.resolve()),
        "source_run_id": legacy.get("run_id") or Unknown(reason),
        "legacy_identity": not isinstance(identity["creation_time_utc"], str),
        "build": legacy.get("build") or manifest["build"],
        "workload": legacy.get("workload") or manifest["workload"],
    })
    return Snapshot(manifest["run_id"], identity, collection, metrics, tables)


def _IsDerivedOriginCsv(path):
    try:
        first_line = path.read_text(encoding="utf-8-sig", errors="replace").splitlines()[0]
    except (OSError, IndexError):
        return False
    return first_line.startswith("base,reserved,committed,ws") or first_line.startswith("sequence,elapsed_s,thread,base,")


def Import(args, run, manifest):
    legacy = ReadJson(args.manifest) if args.manifest else {}
    if not isinstance(legacy, dict) or not isinstance(legacy.get("process", {}), dict) or not isinstance(legacy.get("collection", {}), dict):
        raise ValueError("Historical manifest must contain process and collection objects when provided")

    inp = args.input
    if inp.is_dir():
        if (inp / "trace.log").is_file() and (inp / "same-pid.vmmap.csv").is_file() and (inp / "capture.json").is_file():
            return _ImportVirtualMemory(args, run, manifest, legacy, folder=inp)
        walk_cand = inp / "cdb-full-walk.txt"
        before_cand = inp / "before-dump.umdh.txt"
        if walk_cand.is_file() and before_cand.is_file():
            after_cand = inp / "after-dump.umdh.txt"
            dmp_cands = list(inp.glob("*.dmp"))
            vmmap_cands = [p for p in inp.glob("*.vmmap.csv")]
            return _ImportHeap(
                args, run, manifest, legacy, inp, before_cand,
                umdh_after=after_cand if after_cand.is_file() else None,
                walk_path=walk_cand,
                dmp_path=dmp_cands[0] if len(dmp_cands) == 1 else None,
                adj_vmmap=vmmap_cands[0] if len(vmmap_cands) == 1 else None,
            )
        umdh_cands = list(inp.glob("*.umdh.txt"))
        csv_cands = list(inp.glob("*.csv"))
        if len(umdh_cands) == 1 and not csv_cands:
            return _ImportHeap(args, run, manifest, legacy, inp, umdh_cands[0])
        if len(csv_cands) != 1:
            raise ValueError("Import directory must contain exactly one VMMap CSV or supported heap/WDDM artifacts")
        source = csv_cands[0]
        if _IsDerivedOriginCsv(source):
            return _ImportVirtualMemory(args, run, manifest, legacy, csv_only=source)
    else:
        if inp.name.lower().endswith(".umdh.txt") or inp.suffix.lower() == ".umdh":
            return _ImportHeap(args, run, manifest, legacy, inp.parent, inp)
        if _IsDerivedOriginCsv(inp):
            return _ImportVirtualMemory(args, run, manifest, legacy, csv_only=inp)
        source = inp

    data = DecodeVmmap(source)
    supplied = legacy.get("process", {})
    if supplied.get("pid") not in (None, data["pid"]):
        raise ValueError("Historical manifest PID differs from the VMMap CSV PID")
    reason = "Historical evidence does not provide this identity field"
    identity = {"pid": data["pid"], **{key: supplied.get(key) or Unknown(reason) for key in ("creation_time_utc", "exe_path", "exe_sha256")}}
    collection = {"mode": "imported", "level": 1, "consistency": "non_atomic", "instrumentation": ["VMMap"]}
    for key in ("start_utc", "end_utc", "frame_id"):
        value = legacy.get("collection", {}).get(key)
        collection[key] = (str(value) if type(value) is int and key == "frame_id" else value) if value is not None else Unknown(reason)
    manifest.update({"process": identity, "source_path": str(source.resolve()), "source_run_id": legacy.get("run_id") or Unknown(reason),
                     "legacy_identity": not isinstance(identity["creation_time_utc"], str),
                     "build": legacy.get("build") or manifest["build"], "workload": legacy.get("workload") or manifest["workload"]})
    shutil.copyfile(source, run / "raw/vmmap.csv")
    if args.manifest:
        shutil.copyfile(args.manifest, run / "raw/import-manifest.json")
        manifest["evidence"].append(Artifact(run, "source_manifest", "raw/import-manifest.json"))
    if source.with_suffix(".mmp").is_file():
        shutil.copyfile(source.with_suffix(".mmp"), run / "raw/vmmap.mmp")
        manifest["evidence"].append(Artifact(run, "vmmap_mmp", "raw/vmmap.mmp"))
    metrics, tables = SaveVmmap(run, data, manifest)
    return Snapshot(manifest["run_id"], identity, collection, metrics, tables)


def Report(snapshot, top, run_dir=None, domain=None, label=None):
    ValidateSnapshot(snapshot)
    return BuildRunReportMarkdown(snapshot, top=top, run_dir=run_dir, domain=domain, label=label)


def ReconcileCommand(args):
    ref = f"{args.run}:{args.snapshot}" if args.snapshot else str(args.run)
    bundle = LoadRunBundle(ref)
    ValidateSnapshot(bundle["snapshot"])
    doc = ReconcileRun(bundle, domain=args.domain)
    text = json.dumps(doc, indent=2, ensure_ascii=False) + "\n" if args.json else FormatReconcileMarkdown(doc)
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        WriteText(args.out, text)
    return text


def DiffCommand(args):
    doc = DiffRuns(
        args.before, args.after, group=args.group, top=args.top,
        mode=args.mode, allow_change=args.allow_change,
    )
    before_b = LoadRunBundle(args.before)
    after_b = LoadRunBundle(args.after)
    doc["findings"] = EvaluateDiffRules(doc, before_b, after_b)
    if args.json:
        text = json.dumps(doc, indent=2, ensure_ascii=False) + "\n"
    else:
        text = FormatDiffMarkdown(doc)
        if doc["findings"]:
            text += "\n## Diagnostic rules & next commands\n\n" + FormatRulesMarkdown(doc["findings"])
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        WriteText(args.out, text)
    return text


def GrowthCommand(args):
    doc = AnalyzeGrowth(args.run, metric=args.metric, phase=args.phase)
    doc["findings"] = EvaluateGrowthRules(doc, run_ref=str(args.run[0]))
    if args.json:
        text = json.dumps(doc, indent=2, ensure_ascii=False) + "\n"
    else:
        text = FormatGrowthMarkdown(doc)
        if doc["findings"]:
            text += "\n## Diagnostic rules & next commands\n\n" + FormatRulesMarkdown(doc["findings"])
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        WriteText(args.out, text)
    return text


def ReportCommand(args):
    if args.runs:
        if args.json:
            text = json.dumps(BuildMultiRunReportData(args.runs, top=args.top), indent=2, ensure_ascii=False) + "\n"
        else:
            text = BuildMultiRunReportMarkdown(args.runs, top=args.top)
    else:
        if not args.run:
            raise ValueError("Supply --run <run_dir> or --runs <dir1> <dir2> ...")
        snapshot = ReadJson(args.run / "memory.json")
        ValidateSnapshot(snapshot)
        if args.json:
            doc = BuildRunReportData(snapshot, top=args.top, run_dir=args.run, domain=args.domain, label=args.label)
            text = json.dumps(doc, indent=2, ensure_ascii=False) + "\n"
        else:
            text = Report(snapshot, args.top, run_dir=args.run, domain=args.domain, label=args.label)
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        WriteText(args.out, text)
    return text


def TopCommand(args):
    snapshot = ReadJson(args.run / "memory.json")
    ValidateSnapshot(snapshot)
    if args.snapshot and snapshot["snapshot_id"] != args.snapshot:
        raise ValueError(f"Snapshot {args.snapshot!r} not found in {args.run}")
    if args.domain == "heap":
        if not (args.run / "heap_top.json").is_file():
            raise ValueError(f"Run {args.run} contains no heap_top.json")
        if args.json:
            payload = ReadJson(args.run / "heap_top.json")
            mode = "inclusive" if args.inclusive else "exclusive"
            rows = payload[mode].get(args.group)
            if rows is None:
                raise ValueError(f"Group {args.group!r} unavailable in {mode} mode")
            return json.dumps({
                "denominator_live_bytes": payload["denominator_live_bytes"],
                "denominator_live_blocks": payload["denominator_live_blocks"],
                "mode": mode, "group": args.group, "rows": rows[:args.limit],
            }, indent=2, ensure_ascii=False) + "\n"
        return FormatHeapTop(args.run, group=args.group, limit=args.limit, inclusive=args.inclusive)
    if args.domain == "virtual_memory":
        if not (args.run / "vad_origins.json").is_file():
            raise ValueError(f"Run {args.run} contains no vad_origins.json")
        if args.json:
            payload = ReadJson(args.run / "vad_origins.json")
            key_map = {"engine_owner": "by_engine_owner", "driver_origin": "by_driver_origin", "api_caller": "by_api_caller"}
            if args.group not in key_map:
                raise ValueError(f"Group {args.group!r} unavailable for virtual_memory domain")
            return json.dumps({
                "coverage": payload["coverage"], "group": args.group, "rows": payload[key_map[args.group]][:args.limit],
            }, indent=2, ensure_ascii=False) + "\n"
        return FormatVirtualMemoryTop(args.run, group=args.group, limit=args.limit)
    raise ValueError(f"Unsupported top domain {args.domain!r}")


def ExecuteRun(args):
    run = args.out.resolve()
    run.mkdir(parents=True)
    (run / "logs").mkdir()
    (run / "raw").mkdir()
    invocation = {"argv": sys.argv[1:], "start_utc": UtcNow()}
    WriteJson(run / "invocation.json", invocation)
    unavailable = Unknown("External collection has no authenticated build or workload identity")
    manifest = {"schema_version": 1, "parser_version": kParserVersion, "run_id": uuid.uuid4().hex, "start_utc": invocation["start_utc"],
                "status": "running", "label": getattr(args, "label", None) or Unknown("No label supplied"),
                "build": {k: unavailable for k in ("git_sha", "dirty", "configuration", "modules")},
                "workload": {k: unavailable for k in ("case_id", "case_version", "scene_fingerprint")},
                "host": {"os": platform.platform(), "arch": platform.machine(), "driver": Unknown("Not queried by external L0/L1")},
                "configuration": Unknown("No in-process configuration exporter in L0/L1"), "tools": {}, "evidence": []}
    WriteJson(run / "manifest.json", manifest)
    code = 0
    try:
        if args.command == "capture":
            snapshot = Capture(args, run, manifest)
        elif args.command == "run":
            snapshot = RunOwned(args, run, manifest)
        else:
            snapshot = Import(args, run, manifest)
        references = {item["id"] for item in manifest["evidence"]}
        if any(item["evidence_id"] not in references for item in snapshot["metrics"]):
            raise ValueError("Snapshot references missing raw evidence")
        WriteJson(run / "memory.json", snapshot)
        WriteText(run / "summary.md", Report(snapshot, 20, run_dir=run))
        region_coverage = snapshot["tables"].get("regions", {}).get("coverage", {}).get("availability")
        is_partial = bool(manifest.get("legacy_identity") or region_coverage == "partial" or manifest.get("partial_reason"))
        manifest["status"] = "partial" if is_partial else "success"
    except DependencyBlocked as exc:
        code, manifest["status"], manifest["error"] = 3, "blocked", str(exc)
    except (ValueError, KeyError) as exc:
        code, manifest["status"], manifest["error"] = (2 if args.command == "import" else 4), "invalid_input" if args.command == "import" else "failed", str(exc)
    except FileNotFoundError as exc:
        code, manifest["status"], manifest["error"] = (2 if args.command == "import" else 4), "invalid_input" if args.command == "import" else "failed", str(exc)
    except (OSError, TimeoutError, subprocess.SubprocessError) as exc:
        code, manifest["status"], manifest["error"] = 4, "failed", str(exc)
    manifest["end_utc"] = UtcNow()
    WriteJson(run / "manifest.json", manifest)
    validation = {"status": manifest["status"], "exit_code": code, "reason": manifest.get("error"), "run": str(run)}
    WriteJson(run / "validation.json", validation)
    if code:
        print(manifest["error"], file=sys.stderr)
    print(json.dumps(validation, ensure_ascii=False))
    return code


def _AddHeapOptions(parser):
    parser.add_argument("--cdb", type=Path)
    parser.add_argument("--umdh", type=Path)
    parser.add_argument("--llvm-symbolizer", type=Path)
    parser.add_argument("--llvm-pdbutil", type=Path)
    parser.add_argument("--symbol-path", action="append", default=[])
    parser.add_argument("--rules", type=Path)
    parser.add_argument("--offline", action=argparse.BooleanOptionalAction, default=True)
    parser.add_argument("--heap-base", type=lambda s: int(s, 0))


def ParseArguments():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    doctor = sub.add_parser("doctor")
    doctor.add_argument("--vmmap", type=Path)
    doctor.add_argument("--cdb", type=Path)
    doctor.add_argument("--umdh", type=Path)
    doctor.add_argument("--llvm-symbolizer", type=Path)
    doctor.add_argument("--llvm-pdbutil", type=Path)
    doctor.add_argument("--out", type=Path)
    doctor.add_argument("--json", action="store_true")

    status = sub.add_parser("status")
    status.add_argument("--pid", type=int, required=True)
    status.add_argument("--pipe-name")
    status.add_argument("--session-file", type=Path)
    status.add_argument("--json", action="store_true")

    capture = sub.add_parser("capture")
    capture.add_argument("--pid", type=int, required=True)
    capture.add_argument("--level", type=int, choices=(0, 1, 2, 3), default=0)
    capture.add_argument("--target", choices=("process", "vmmap", "heap", "virtual-memory", "writecombine", "private-rw"), default="heap")
    capture.add_argument("--out", type=Path, required=True)
    capture.add_argument("--vmmap", type=Path)
    capture.add_argument("--pipe-name")
    capture.add_argument("--session-file", type=Path)
    capture.add_argument("--label")
    capture.add_argument("--timeout", type=float, default=60)
    capture.add_argument("--interval-ms", type=int)
    capture.add_argument("--duration-sec", type=float)
    capture.add_argument("--freeze", action="store_true")
    capture.add_argument("--authorize-freeze", action="store_true")
    _AddHeapOptions(capture)

    run_cmd = sub.add_parser("run")
    run_cmd.add_argument("--case")
    run_cmd.add_argument("--cases-file", type=Path)
    run_cmd.add_argument("--project", type=Path)
    run_cmd.add_argument("--scene")
    run_cmd.add_argument("--exe", type=Path)
    run_cmd.add_argument("--args", nargs="*", default=[])
    run_cmd.add_argument("--target-arg", action="append", default=[])
    run_cmd.add_argument("--level", type=int, choices=(0, 1, 2, 3), default=2)
    run_cmd.add_argument("--target", choices=("heap", "virtual-memory", "writecombine", "private-rw"), default="heap")
    run_cmd.add_argument("--out", type=Path, required=True)
    run_cmd.add_argument("--label")
    run_cmd.add_argument("--timeout", type=float, default=120)
    run_cmd.add_argument("--ready-file", type=Path)
    run_cmd.add_argument("--ready-delay-sec", type=float, default=0.5)
    run_cmd.add_argument("--freeze", action="store_true")
    run_cmd.add_argument("--authorize-freeze", action="store_true")
    run_cmd.add_argument("--etw", action="store_true")
    run_cmd.add_argument("--keep-alive", action="store_true")
    _AddHeapOptions(run_cmd)

    imported = sub.add_parser("import")
    imported.add_argument("--input", type=Path, required=True)
    imported.add_argument("--manifest", type=Path)
    imported.add_argument("--out", type=Path, required=True)
    imported.add_argument("--symbol-images", type=Path, action="append", default=[])
    _AddHeapOptions(imported)

    report = sub.add_parser("report")
    report.add_argument("--run", type=Path)
    report.add_argument("--runs", nargs="+", default=[])
    report.add_argument("--top", type=int, choices=range(1, 101), metavar="1-100", default=20)
    report.add_argument("--domain", choices=("all", "process", "heap", "virtual_memory", "engine"), default="all")
    report.add_argument("--label")
    report.add_argument("--json", action="store_true")
    report.add_argument("--out", type=Path)

    reconcile = sub.add_parser("reconcile")
    reconcile.add_argument("--run", type=Path, required=True)
    reconcile.add_argument("--snapshot")
    reconcile.add_argument("--domain", choices=("all", "process", "heap", "virtual_memory", "engine"), default="all")
    reconcile.add_argument("--json", action="store_true")
    reconcile.add_argument("--out", type=Path)

    diff_cmd = sub.add_parser("diff")
    diff_cmd.add_argument("--before", required=True)
    diff_cmd.add_argument("--after", required=True)
    diff_cmd.add_argument("--group", choices=("auto", "metric", "category", "module", "callsite", "subsystem", "owner", "pool", "resource"), default="auto")
    diff_cmd.add_argument("--top", type=int, choices=range(1, 501), metavar="1-500", default=20)
    diff_cmd.add_argument("--mode", choices=("standard", "build_regression", "config_ab"), default="standard")
    diff_cmd.add_argument("--allow-change", action="append", default=[])
    diff_cmd.add_argument("--json", action="store_true")
    diff_cmd.add_argument("--out", type=Path)

    growth_cmd = sub.add_parser("growth")
    growth_cmd.add_argument("--run", nargs="+", action="extend", required=True)
    growth_cmd.add_argument("--metric", default="os_process.process.private_commit")
    growth_cmd.add_argument("--phase")
    growth_cmd.add_argument("--json", action="store_true")
    growth_cmd.add_argument("--out", type=Path)

    top_cmd = sub.add_parser("top")
    top_cmd.add_argument("--run", type=Path, required=True)
    top_cmd.add_argument("--snapshot")
    top_cmd.add_argument("--domain", choices=("heap", "virtual_memory"), default="heap")
    top_cmd.add_argument("--group", choices=("callsite", "module", "subsystem", "size_bin", "heap", "engine_owner", "driver_origin", "api_caller"), default="callsite")
    top_cmd.add_argument("--limit", type=int, choices=range(1, 501), metavar="1-500", default=30)
    top_cmd.add_argument("--inclusive", action="store_true")
    top_cmd.add_argument("--json", action="store_true")

    args = parser.parse_args()
    if args.command == "capture":
        if not 0 < args.timeout <= 600 or not 0 < args.pid < 2 ** 32:
            parser.error("--timeout must be in (0, 600] seconds and --pid must be a positive Win32 PID")
        if (args.interval_ms is None) != (args.duration_sec is None):
            parser.error("Set --interval-ms and --duration-sec together")
        if args.interval_ms is not None:
            if args.interval_ms < 50 or not 0 < args.duration_sec <= 600:
                parser.error("Sampling interval must be at least 50 ms and duration in (0, 600] seconds")
            if args.duration_sec * 1000 // args.interval_ms + 1 > kMaxSamples:
                parser.error(f"Sampling is limited to {kMaxSamples} points")
    return args


def main():
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8")
    args = ParseArguments()
    try:
        if args.command == "doctor":
            print(json.dumps(Doctor(args), ensure_ascii=False, indent=2 if args.json else None))
        elif args.command == "status":
            out = ReadProcess(args.pid)
            pipe_name = _ResolveEnginePipe(args)
            if pipe_name:
                out["engine_telemetry"] = InvokeAutomationPipe(pipe_name, "memory.stats", {"include_gpu": True})
            elif getattr(args, "pipe_name", None) or getattr(args, "session_file", None):
                out["engine_telemetry"] = {"connected": False, "reason": "Engine session pipe not found", "result": None}
            print(json.dumps(out, ensure_ascii=False, indent=2 if args.json else None))
        elif args.command == "report":
            print(ReportCommand(args), end="")
        elif args.command == "reconcile":
            print(ReconcileCommand(args), end="")
        elif args.command == "diff":
            print(DiffCommand(args), end="")
        elif args.command == "growth":
            print(GrowthCommand(args), end="")
        elif args.command == "top":
            print(TopCommand(args), end="")
        else:
            return ExecuteRun(args)
    except DependencyBlocked as exc:
        print(exc, file=sys.stderr)
        return 3
    except (ValueError, KeyError, OSError) as exc:
        print(exc, file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
