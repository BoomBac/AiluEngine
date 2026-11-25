"""Live allocation attribution, inclusive/exclusive aggregation, coverage, and heap reports."""

import bisect
import csv
import json
from collections import Counter, defaultdict
from pathlib import Path

from analysis.symbols import SymbolResolver

kDefaultRulesPath = Path(__file__).resolve().parents[1] / "config/heap_attribution_rules.json"
kSizeBins = (
    ("<=64B", 0, 64),
    ("65B-512B", 65, 512),
    ("513B-4KiB", 513, 4096),
    ("4KiB-64KiB", 4097, 65536),
    ("64KiB-1MiB", 65537, 1048576),
    (">1MiB", 1048577, None),
)


def LoadRules(rules_path=None):
    path = Path(rules_path) if rules_path else kDefaultRulesPath
    return json.loads(path.read_text(encoding="utf-8-sig"))


def _SizeBin(num_bytes):
    for label, lo, hi in kSizeBins:
        if num_bytes >= lo and (hi is None or num_bytes <= hi):
            return label
    return ">1MiB"


def _MapPcToModuleRva(pc, modules, starts):
    if pc <= 0:
        return "(unmapped)", pc
    addr = pc - 1
    idx = bisect.bisect_right(starts, addr) - 1
    if idx >= 0:
        mod = modules[idx]
        if addr < mod["base"] + mod["size"]:
            return mod["name"], addr - mod["base"]
    return "(unmapped)", pc


def _IsWrapperFrame(symbol, rules):
    if not symbol:
        return False
    raw_fn = symbol.get("raw_function") or ""
    disp_fn = symbol.get("display_function") or ""
    file_path = (symbol.get("file") or "").lower()
    if any(raw_fn.startswith(p) or disp_fn.startswith(p) for p in rules.get("wrapper_function_prefixes", ())):
        return True
    if file_path and any(pat.lower() in file_path for pat in rules.get("wrapper_file_patterns", ())):
        return True
    return False


def _ClassifySubsystem(module_name, symbol, rules):
    if module_name == "(missing stack)":
        return "Unknown"
    if module_name == "(OS/CRT only)":
        return "OS/CRT"
    if module_name == "(unmapped)":
        return "Unknown"
    raw_fn = (symbol or {}).get("raw_function") or ""
    disp_fn = (symbol or {}).get("display_function") or ""
    file_path = ((symbol or {}).get("file") or "").lower()
    for rule in rules.get("subsystem_rules", ()):
        if module_name in {m.lower() for m in rule.get("modules", ())}:
            return rule["subsystem"]
        if file_path and any(pat.lower() in file_path for pat in rule.get("file_patterns", ())):
            return rule["subsystem"]
        if any(raw_fn.startswith(p) or disp_fn.startswith(p) for p in rule.get("function_prefixes", ())):
            return rule["subsystem"]
    if module_name in {m.lower() for m in rules.get("driver_modules", ())}:
        return "GraphicsDriver"
    if module_name in {m.lower() for m in rules.get("debug_tooling_modules", ())}:
        return "DebugTooling"
    if module_name.endswith(".exe") or "ailu" in module_name or "engine" in module_name:
        return "Application"
    return "ThirdParty"


def _FormatFrame(module, rva, symbol):
    if module == "(unmapped)":
        return f"(unmapped)+0x{rva:x}"
    if not symbol:
        return f"{module}+0x{rva:x}"
    disp = symbol.get("display_function") or f"{module}+0x{rva:x}"
    label = disp if disp.startswith(module) else f"{module}!{disp}"
    if symbol.get("file"):
        return f"{label} [{symbol['file']}:{symbol['line']}]"
    return label


def AttributeAllocations(
    run_id,
    snapshot_id,
    records,
    modules,
    cache_dir,
    rules=None,
    symbol_paths=(),
    extra_dirs=(),
    llvm_symbolizer=None,
    llvm_pdbutil=None,
    offline=True,
):
    """Symbolize unique stacks, assign exclusive owners/callsites, and compute deduplicated inclusive tables."""
    rules = rules or LoadRules()
    allocator_modules = {m.lower() for m in rules.get("allocator_modules", ())}
    modules_sorted = sorted(modules, key=lambda m: m["base"])
    starts = [m["base"] for m in modules_sorted]
    modules_by_name = {m["name"]: m for m in modules_sorted}

    unique_stacks = sorted({rec["stack_pcs"] for rec in records if rec["stack_pcs"]})
    mapped_stacks = {}
    addrs_by_mod = defaultdict(set)
    for pcs in unique_stacks:
        frames = [_MapPcToModuleRva(pc, modules_sorted, starts) for pc in pcs]
        mapped_stacks[pcs] = frames
        for mod, rva in frames:
            if mod in modules_by_name:
                addrs_by_mod[mod].add(rva)

    resolver = SymbolResolver(
        cache_dir=cache_dir,
        symbol_paths=symbol_paths,
        extra_dirs=extra_dirs,
        llvm_symbolizer=llvm_symbolizer,
        llvm_pdbutil=llvm_pdbutil,
        offline=offline,
    )
    resolved = resolver.ResolveModules(modules_by_name, addrs_by_mod)

    stack_meta = {}
    for idx, pcs in enumerate(unique_stacks):
        stack_id = f"stk_{idx:06d}"
        frames = mapped_stacks[pcs]
        direct = next((f for f in frames if f[0] not in allocator_modules and f[0] != "(unmapped)"), None)
        if direct is not None:
            owner_mod = direct[0]
            # Pick the first non-wrapper responsibility frame inside owner_mod; keep third-party/driver ownership separate.
            in_owner = [f for f in frames if f[0] == owner_mod]
            chosen = next((f for f in in_owner if not _IsWrapperFrame(resolved.get(f), rules)), direct)
            chosen_sym = resolved.get(chosen)
            callsite_key = f"{chosen[0]}!0x{chosen[1]:x}"
            callsite_label = _FormatFrame(chosen[0], chosen[1], chosen_sym)
            subsystem = _ClassifySubsystem(owner_mod, chosen_sym, rules)
            status = "attributed" if subsystem not in ("ThirdParty", "GraphicsDriver", "DebugTooling") else subsystem.lower()
            sym_source = (chosen_sym or {}).get("source", "module_offset")
        elif any(f[0] in allocator_modules for f in frames):
            owner_mod = "(OS/CRT only)"
            chosen = frames[0]
            chosen_sym = resolved.get(chosen)
            callsite_key = "(OS/CRT only)"
            callsite_label = _FormatFrame(chosen[0], chosen[1], chosen_sym)
            subsystem = "OS/CRT"
            status = "os_crt_only"
            sym_source = (chosen_sym or {}).get("source", "module_offset")
        else:
            owner_mod = "(unmapped)"
            chosen = frames[0]
            chosen_sym = None
            callsite_key = "(unmapped)"
            callsite_label = f"(unmapped)+0x{chosen[1]:x}"
            subsystem = "Unknown"
            status = "unmapped"
            sym_source = "unknown"

        formatted_frames = []
        unique_inc_modules = set()
        unique_inc_callsites = set()
        for mod, rva in frames:
            sym = resolved.get((mod, rva))
            label = _FormatFrame(mod, rva, sym)
            formatted_frames.append({"module": mod, "rva": f"0x{rva:x}", "label": label,
                                     "raw_function": (sym or {}).get("raw_function", ""),
                                     "file": (sym or {}).get("file", ""), "line": (sym or {}).get("line", 0),
                                     "symbol_source": (sym or {}).get("source", "unknown")})
            unique_inc_modules.add(mod)
            unique_inc_callsites.add((f"{mod}!0x{rva:x}", label, mod))

        stack_meta[pcs] = {
            "stack_id": stack_id,
            "owner_module": owner_mod,
            "callsite_key": callsite_key,
            "callsite": callsite_label,
            "subsystem": subsystem,
            "attribution_status": status,
            "symbol_source": sym_source,
            "frames": formatted_frames,
            "inc_modules": sorted(unique_inc_modules),
            "inc_callsites": sorted(unique_inc_callsites),
        }

    allocations = []
    excl_modules = defaultdict(lambda: [0, 0, 0])
    excl_callsites = defaultdict(lambda: [0, 0, 0, "", "", ""])
    excl_subsystems = defaultdict(lambda: [0, 0, 0])
    excl_size_bins = defaultdict(lambda: [0, 0, 0])
    excl_heaps = defaultdict(lambda: [0, 0, 0])
    inc_modules = defaultdict(lambda: [0, 0])
    inc_callsites = defaultdict(lambda: [0, 0, ""])

    cov_bytes = Counter()
    cov_blocks = Counter()
    unknown_modules = Counter()

    for rec in records:
        req = rec["requested_bytes"]
        actual = rec["actual_bytes"]
        bin_label = _SizeBin(req)
        heap_key = f"heap_{rec['heap_id']} ({rec['heap_base']})"

        if not rec["stack_pcs"]:
            meta = {
                "stack_id": None,
                "owner_module": "(missing stack)",
                "callsite_key": "(missing stack)",
                "callsite": "(missing stack)",
                "subsystem": "Unknown",
                "attribution_status": "missing_stack",
                "symbol_source": "none",
                "inc_modules": (),
                "inc_callsites": (),
            }
        else:
            meta = stack_meta[rec["stack_pcs"]]

        allocations.append({
            "run_id": run_id,
            "snapshot_id": snapshot_id,
            "heap_id": rec["heap_id"],
            "heap_base": rec["heap_base"],
            "address": rec["address"],
            "generation": rec["generation"],
            "requested_bytes": str(req),
            "actual_bytes": str(actual),
            "overhead_bytes": str(rec["overhead_bytes"]),
            "block_kind": rec["block_kind"],
            "stack_id": meta["stack_id"],
            "stack_source": rec["stack_source"],
            "evidence_id": rec["evidence_id"],
            "attribution_status": meta["attribution_status"],
            "symbol_source": meta["symbol_source"],
            "module": meta["owner_module"],
            "callsite_key": meta["callsite_key"],
            "callsite": meta["callsite"],
            "subsystem": meta["subsystem"],
        })

        for bucket, key in ((excl_modules, meta["owner_module"]), (excl_subsystems, meta["subsystem"]),
                            (excl_size_bins, bin_label), (excl_heaps, heap_key)):
            bucket[key][0] += req
            bucket[key][1] += actual
            bucket[key][2] += 1

        cs = excl_callsites[meta["callsite_key"]]
        cs[0] += req
        cs[1] += actual
        cs[2] += 1
        cs[3] = meta["callsite"]
        cs[4] = meta["owner_module"]
        cs[5] = meta["subsystem"]

        # Inclusive aggregation deduplicates repeated/recursive frames per allocation.
        for mod in meta["inc_modules"]:
            inc_modules[mod][0] += req
            inc_modules[mod][1] += 1
        for cs_key, cs_label, cs_mod in meta["inc_callsites"]:
            entry = inc_callsites[cs_key]
            entry[0] += req
            entry[1] += 1
            entry[2] = cs_label

        cov_bytes["total"] += req
        cov_blocks["total"] += 1
        if meta["stack_id"] is not None:
            cov_bytes["has_stack"] += req
            cov_blocks["has_stack"] += 1
        else:
            cov_bytes["missing_stack"] += req
            cov_blocks["missing_stack"] += 1

        sym_src = meta["symbol_source"]
        if sym_src == "exact_pdb":
            cov_bytes["symbolized_exact_pdb"] += req
            cov_blocks["symbolized_exact_pdb"] += 1
            cov_bytes["symbolized_any"] += req
            cov_blocks["symbolized_any"] += 1
        elif sym_src in ("pdb_public", "pe_export"):
            cov_bytes["symbolized_public_or_export"] += req
            cov_blocks["symbolized_public_or_export"] += 1
            cov_bytes["symbolized_any"] += req
            cov_blocks["symbolized_any"] += 1
        else:
            if meta["owner_module"] not in ("(missing stack)", "(unmapped)"):
                unknown_modules[meta["owner_module"]] += req

        if meta["attribution_status"] == "attributed":
            cov_bytes["business_attributed"] += req
            cov_blocks["business_attributed"] += 1
        elif meta["attribution_status"] in ("thirdparty", "graphicsdriver", "debugtooling"):
            cov_bytes["third_party_or_driver"] += req
            cov_blocks["third_party_or_driver"] += 1
        elif meta["attribution_status"] == "os_crt_only":
            cov_bytes["os_crt_only"] += req
            cov_blocks["os_crt_only"] += 1
        elif meta["attribution_status"] == "unmapped":
            cov_bytes["unmapped"] += req
            cov_blocks["unmapped"] += 1

    total_bytes = cov_bytes["total"]
    total_blocks = cov_blocks["total"]

    def _Rows(mapping, key_name="group"):
        items = sorted(mapping.items(), key=lambda kv: (-kv[1][0], kv[0]))
        return [
            {
                key_name: key,
                "requested_bytes": str(vals[0]),
                "actual_bytes": str(vals[1]),
                "live_blocks": str(vals[2]),
                "share_pct": round(vals[0] * 100.0 / total_bytes, 4) if total_bytes else 0.0,
            }
            for key, vals in items
        ]

    callsite_rows = [
        {
            "callsite_key": key,
            "callsite": vals[3],
            "module": vals[4],
            "subsystem": vals[5],
            "requested_bytes": str(vals[0]),
            "actual_bytes": str(vals[1]),
            "live_blocks": str(vals[2]),
            "share_pct": round(vals[0] * 100.0 / total_bytes, 4) if total_bytes else 0.0,
        }
        for key, vals in sorted(excl_callsites.items(), key=lambda kv: (-kv[1][0], kv[0]))
    ]

    inc_module_rows = [
        {
            "module": key,
            "inclusive_requested_bytes": str(vals[0]),
            "inclusive_live_blocks": str(vals[1]),
            "share_pct": round(vals[0] * 100.0 / total_bytes, 4) if total_bytes else 0.0,
        }
        for key, vals in sorted(inc_modules.items(), key=lambda kv: (-kv[1][0], kv[0]))
    ]
    inc_callsite_rows = [
        {
            "callsite_key": key,
            "callsite": vals[2],
            "inclusive_requested_bytes": str(vals[0]),
            "inclusive_live_blocks": str(vals[1]),
            "share_pct": round(vals[0] * 100.0 / total_bytes, 4) if total_bytes else 0.0,
        }
        for key, vals in sorted(inc_callsites.items(), key=lambda kv: (-kv[1][0], kv[0]))
    ]

    coverage = {
        "denominator_live_bytes": str(total_bytes),
        "denominator_live_blocks": str(total_blocks),
        "bytes": {k: str(cov_bytes.get(k, 0)) for k in (
            "total", "has_stack", "symbolized_exact_pdb", "symbolized_public_or_export", "symbolized_any",
            "business_attributed", "third_party_or_driver", "os_crt_only", "missing_stack", "unmapped")},
        "blocks": {k: str(cov_blocks.get(k, 0)) for k in (
            "total", "has_stack", "symbolized_exact_pdb", "symbolized_public_or_export", "symbolized_any",
            "business_attributed", "third_party_or_driver", "os_crt_only", "missing_stack", "unmapped")},
        "stack_coverage_pct": round(cov_bytes["has_stack"] * 100.0 / total_bytes, 4) if total_bytes else 0.0,
        "symbol_coverage_pct": round(cov_bytes["symbolized_any"] * 100.0 / total_bytes, 4) if total_bytes else 0.0,
        "exact_pdb_coverage_pct": round(cov_bytes["symbolized_exact_pdb"] * 100.0 / total_bytes, 4) if total_bytes else 0.0,
        "top_unknown_modules": [{"module": m, "requested_bytes": str(b)} for m, b in unknown_modules.most_common(10)],
        "module_symbol_status": resolver.module_reports,
    }

    heap_top = {
        "denominator_live_bytes": str(total_bytes),
        "denominator_live_blocks": str(total_blocks),
        "exclusive": {
            "additive": True,
            "module": _Rows(excl_modules, "module"),
            "callsite": callsite_rows,
            "subsystem": _Rows(excl_subsystems, "subsystem"),
            "size_bin": _Rows(excl_size_bins, "size_bin"),
            "heap": _Rows(excl_heaps, "heap"),
        },
        "inclusive": {
            "additive": False,
            "note": "Inclusive counts are deduplicated per allocation stack and MUST NOT be summed across rows.",
            "module": inc_module_rows,
            "callsite": inc_callsite_rows,
        },
    }

    stacks_export = {
        meta["stack_id"]: {
            "owner_module": meta["owner_module"],
            "callsite": meta["callsite"],
            "subsystem": meta["subsystem"],
            "frames": meta["frames"],
        }
        for meta in stack_meta.values()
    }

    return {
        "allocations": allocations,
        "stacks": stacks_export,
        "coverage": coverage,
        "heap_top": heap_top,
    }


def WriteHeapOutputs(run_dir, accounting, attribution):
    """Write heap_accounting.json, coverage.json, heap_top.json, stacks.json, and heap_allocations.jsonl."""
    run_dir = Path(run_dir)
    (run_dir / "heap_accounting.json").write_text(json.dumps(accounting, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    (run_dir / "coverage.json").write_text(json.dumps(attribution["coverage"], indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    (run_dir / "heap_top.json").write_text(json.dumps(attribution["heap_top"], indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    (run_dir / "heap_stacks.json").write_text(json.dumps(attribution["stacks"], indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    with (run_dir / "heap_allocations.jsonl").open("w", encoding="utf-8", newline="\n") as file:
        for row in attribution["allocations"]:
            file.write(json.dumps(row, ensure_ascii=False) + "\n")
    with (run_dir / "heap_top_callsites.csv").open("w", encoding="utf-8-sig", newline="") as file:
        writer = csv.writer(file)
        writer.writerow(("module", "subsystem", "callsite", "requested_bytes", "actual_bytes", "live_blocks", "share_pct"))
        for row in attribution["heap_top"]["exclusive"]["callsite"]:
            writer.writerow((row["module"], row["subsystem"], row["callsite"],
                             row["requested_bytes"], row["actual_bytes"], row["live_blocks"], row["share_pct"]))
