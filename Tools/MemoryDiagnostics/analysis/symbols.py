"""Out-of-process symbolization with PDB GUID+age verification, PE export fallback, and identity-keyed cache."""

import bisect
import json
import os
import re
import shutil
import struct
import subprocess
from pathlib import Path, PureWindowsPath

from capture.heap_capture import LocateLlvmTool

kResolverVersion = 1
kMaxDisplacement = 0x1000
kHidden = getattr(subprocess, "CREATE_NO_WINDOW", 0)
kNoisePrefixes = (
    "class ", "struct ", "enum ", "union ", "const ", "volatile ",
    "__cdecl ", "__fastcall ", "__stdcall ", "__thiscall ", "__vectorcall ",
)
kGuidRe = re.compile(r"^GUID:\s*\{?([0-9A-Fa-f-]+)\}?\s*$")
kAgeRe = re.compile(r"^Age:\s*(\d+)\s*$")


def CanonicalizeName(name, max_template=40, max_len=150):
    """Compact C++ symbol name for display without losing raw symbol identity in aggregation keys."""
    if not name or not name.strip():
        return "(unknown)"
    text = name.strip()
    changed = True
    while changed:
        changed = False
        for prefix in kNoisePrefixes:
            if prefix in text:
                text = text.replace(prefix, "")
                changed = True
    text = _CutParameterList(text)
    text = _CollapseTemplates(text, max_template)
    return text if len(text) <= max_len else text[:max_len] + "..."


def _CutParameterList(text):
    search_from = 0
    while True:
        index = text.find("(", search_from)
        if index < 0:
            return text
        depth = 0
        for i in range(index - 1, -1, -1):
            ch = text[i]
            if ch == ">":
                depth += 1
            elif ch == "<":
                depth -= 1
            elif depth == 0 and ch == ")":
                depth = -1
                break
        if depth == -1:
            search_from = index + 1
            continue
        if not text[:index].endswith("operator"):
            return text[:index].rstrip()
        close = text.find(")", index)
        if close < 0:
            return text
        head = text[:close + 1]
        rest = text[close + 1:]
        next_paren = rest.find("(")
        return head if next_paren < 0 else head + rest[:next_paren].rstrip()


def _CollapseTemplates(text, max_inner):
    for _ in range(12):
        open_idx = -1
        replaced = False
        out = []
        for ch in text:
            if ch == "<":
                open_idx = len(out)
                out.append(ch)
            elif ch == ">" and open_idx >= 0:
                inner_len = len(out) - open_idx - 1
                if inner_len > max_inner:
                    del out[open_idx + 1:]
                    out.append("…")
                    replaced = True
                out.append(ch)
                open_idx = -1
            else:
                out.append(ch)
        text = "".join(out)
        if not replaced:
            break
    return text


def _RvaToFileOffset(sections, rva):
    for virt_size, virt_addr, raw_size, raw_ptr in sections:
        span = max(virt_size, raw_size)
        if virt_addr <= rva < virt_addr + span:
            offset = raw_ptr + (rva - virt_addr)
            return offset
    return None


def ReadPeInfo(path):
    """Read PE headers, RSDS CodeView GUID+age, and Export Address Table from a PE binary."""
    data = Path(path).read_bytes()
    if len(data) < 0x40 or data[:2] != b"MZ":
        return None
    pe_offset = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_offset <= 0 or pe_offset + 24 > len(data) or data[pe_offset:pe_offset + 4] != b"PE\x00\x00":
        return None
    machine, sec_count, timestamp, _, _, opt_size, _ = struct.unpack_from("<HHIIIHH", data, pe_offset + 4)
    opt_offset = pe_offset + 24
    if opt_offset + opt_size > len(data) or opt_size < 24:
        return None
    magic = struct.unpack_from("<H", data, opt_offset)[0]
    if magic == 0x20B:
        image_base = struct.unpack_from("<Q", data, opt_offset + 24)[0]
        dd_offset = opt_offset + 112
    elif magic == 0x10B:
        image_base = struct.unpack_from("<I", data, opt_offset + 28)[0]
        dd_offset = opt_offset + 96
    else:
        return None
    sections = []
    sec_table = opt_offset + opt_size
    for i in range(sec_count):
        off = sec_table + i * 40
        if off + 40 > len(data):
            break
        vsize, vaddr, rsize, rptr = struct.unpack_from("<IIII", data, off + 8)
        sections.append((vsize, vaddr, rsize, rptr))

    pdb_guid, pdb_age, pdb_name = None, None, None
    if dd_offset + 7 * 8 <= opt_offset + opt_size:
        dbg_rva, dbg_size = struct.unpack_from("<II", data, dd_offset + 6 * 8)
        if dbg_rva and dbg_size:
            dbg_off = _RvaToFileOffset(sections, dbg_rva)
            if dbg_off is not None:
                for idx in range(dbg_size // 28):
                    eoff = dbg_off + idx * 28
                    if eoff + 28 > len(data):
                        break
                    dbg_type = struct.unpack_from("<I", data, eoff + 12)[0]
                    raw_ptr = struct.unpack_from("<I", data, eoff + 24)[0]
                    if dbg_type == 2 and raw_ptr and raw_ptr + 24 < len(data) and data[raw_ptr:raw_ptr + 4] == b"RSDS":
                        raw_guid = data[raw_ptr + 4:raw_ptr + 20]
                        d1, d2, d3 = struct.unpack_from("<IHH", raw_guid, 0)
                        pdb_guid = f"{d1:08x}{d2:04x}{d3:04x}{raw_guid[8:].hex()}"
                        pdb_age = struct.unpack_from("<I", data, raw_ptr + 20)[0]
                        end_name = data.find(b"\x00", raw_ptr + 24, min(len(data), raw_ptr + 540))
                        if end_name > raw_ptr + 24:
                            pdb_name = data[raw_ptr + 24:end_name].decode("utf-8", errors="replace")
                        break

    exports = []
    if dd_offset + 8 <= opt_offset + opt_size:
        exp_rva, exp_size = struct.unpack_from("<II", data, dd_offset)
        if exp_rva and exp_size:
            exp_off = _RvaToFileOffset(sections, exp_rva)
            if exp_off is not None and exp_off + 40 <= len(data):
                num_funcs, num_names, addr_rva, names_rva, ord_rva = struct.unpack_from("<IIIII", data, exp_off + 20)
                addr_off = _RvaToFileOffset(sections, addr_rva)
                names_off = _RvaToFileOffset(sections, names_rva)
                ord_off = _RvaToFileOffset(sections, ord_rva)
                if addr_off is not None and names_off is not None and ord_off is not None:
                    for idx in range(min(num_names, 100_000)):
                        if names_off + (idx + 1) * 4 > len(data) or ord_off + (idx + 1) * 2 > len(data):
                            break
                        name_rva = struct.unpack_from("<I", data, names_off + idx * 4)[0]
                        ordinal = struct.unpack_from("<H", data, ord_off + idx * 2)[0]
                        if ordinal >= num_funcs or addr_off + (ordinal + 1) * 4 > len(data):
                            continue
                        func_rva = struct.unpack_from("<I", data, addr_off + ordinal * 4)[0]
                        if exp_rva <= func_rva < exp_rva + exp_size:
                            continue  # Skip export forwarders
                        name_off = _RvaToFileOffset(sections, name_rva)
                        if name_off is None:
                            continue
                        end_ch = data.find(b"\x00", name_off, min(len(data), name_off + 512))
                        if end_ch > name_off:
                            exports.append((func_rva, data[name_off:end_ch].decode("utf-8", errors="replace")))
                    exports.sort(key=lambda item: item[0])

    return {
        "machine": machine,
        "timestamp": timestamp,
        "image_base": image_base,
        "pdb_guid": pdb_guid,
        "pdb_age": pdb_age,
        "pdb_name": pdb_name,
        "sections": sections,
        "exports": exports,
    }


def PatchCodeView(source_path, target_path, pdb_guid, pdb_age, pdb_name):
    """Rewrite RSDS CodeView record on a staged PE copy so llvm-symbolizer pairs with the verified PDB."""
    data = bytearray(Path(source_path).read_bytes())
    if len(data) < 0x40 or data[:2] != b"MZ":
        return False
    pe_offset = struct.unpack_from("<I", data, 0x3C)[0]
    if pe_offset <= 0 or pe_offset + 24 > len(data) or data[pe_offset:pe_offset + 4] != b"PE\x00\x00":
        return False
    sec_count = struct.unpack_from("<H", data, pe_offset + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe_offset + 20)[0]
    opt_offset = pe_offset + 24
    magic = struct.unpack_from("<H", data, opt_offset)[0]
    dd_offset = opt_offset + (112 if magic == 0x20B else 96)
    dbg_rva, dbg_size = struct.unpack_from("<II", data, dd_offset + 6 * 8)
    if not dbg_rva or not dbg_size:
        return False
    sections = [struct.unpack_from("<IIII", data, opt_offset + opt_size + i * 40 + 8) for i in range(sec_count)]
    dbg_off = _RvaToFileOffset(sections, dbg_rva)
    if dbg_off is None:
        return False
    guid_bytes = bytes.fromhex(pdb_guid.replace("-", ""))
    if len(guid_bytes) != 16:
        return False
    rsds_guid = struct.pack("<IHH", int.from_bytes(guid_bytes[0:4], "big"),
                            int.from_bytes(guid_bytes[4:6], "big"),
                            int.from_bytes(guid_bytes[6:8], "big")) + guid_bytes[8:]
    for idx in range(dbg_size // 28):
        eoff = dbg_off + idx * 28
        if eoff + 28 > len(data):
            break
        if struct.unpack_from("<I", data, eoff + 12)[0] != 2:
            continue
        raw_ptr = struct.unpack_from("<I", data, eoff + 24)[0]
        raw_size = struct.unpack_from("<I", data, eoff + 16)[0]
        if raw_ptr <= 0 or raw_ptr + 24 >= len(data) or data[raw_ptr:raw_ptr + 4] != b"RSDS":
            continue
        name_bytes = pdb_name.encode("utf-8") + b"\x00"
        if 24 + len(name_bytes) > raw_size:
            return False
        data[raw_ptr + 4:raw_ptr + 20] = rsds_guid
        struct.pack_into("<I", data, raw_ptr + 20, pdb_age)
        data[raw_ptr + 24:raw_ptr + 24 + len(name_bytes)] = name_bytes
        Path(target_path).parent.mkdir(parents=True, exist_ok=True)
        Path(target_path).write_bytes(bytes(data))
        return True
    return False


def ReadPdbIdentity(llvm_pdbutil, pdb_path):
    """Read GUID and Age from a PDB via llvm-pdbutil dump -summary."""
    proc = subprocess.run([str(llvm_pdbutil), "dump", "-summary", str(pdb_path)],
                          capture_output=True, text=True, encoding="utf-8", errors="replace",
                          creationflags=kHidden, check=False)
    if proc.returncode != 0:
        return None, None
    guid, age = None, None
    for raw in proc.stdout.splitlines():
        line = raw.strip()
        if match := kGuidRe.match(line):
            guid = match.group(1).replace("-", "").lower()
        elif match := kAgeRe.match(line):
            age = int(match.group(1))
    return guid, age


def SymbolCacheRoots(symbol_paths=()):
    roots = []
    for entry in symbol_paths:
        if entry:
            roots.append(Path(entry))
    env_sym = os.environ.get("_NT_SYMBOL_PATH", "")
    for item in env_sym.split(";"):
        trimmed = item.strip()
        if not trimmed:
            continue
        if "*" in trimmed:
            parts = [p for p in trimmed.split("*") if p and not p.startswith(("http://", "https://", "srv"))]
            for part in parts:
                if Path(part).is_dir():
                    roots.append(Path(part))
        elif Path(trimmed).is_dir():
            roots.append(Path(trimmed))
    dedup = []
    seen = set()
    for root in roots:
        key = str(root).lower()
        if key not in seen:
            seen.add(key)
            dedup.append(root)
    return dedup


def _CandidateImages(module, extra_dirs=()):
    name = PureWindowsPath(module["path"]).name
    stem = PureWindowsPath(name).stem
    candidates = []
    for folder in extra_dirs:
        if folder:
            candidates.append(Path(folder) / name)
            candidates.append(Path(folder) / f"{stem}.dll")
            candidates.append(Path(folder) / f"{stem}.exe")
    if module.get("path"):
        candidates.append(Path(module["path"]))
    seen = set()
    out = []
    for cand in candidates:
        key = str(cand).lower()
        if key not in seen and cand.is_file():
            seen.add(key)
            out.append(cand)
    return out


def FindMatchingPdb(module, llvm_pdbutil, symbol_paths=(), extra_dirs=()):
    """Locate a PDB matching the sampled module's exact CodeView GUID and age."""
    target_guid = (module.get("pdb_guid") or "").replace("-", "").lower()
    target_age = module.get("pdb_age")
    pdb_raw = module.get("pdb_name") or ""
    pdb_file = PureWindowsPath(pdb_raw).name if pdb_raw else ""
    if not target_guid or target_age is None:
        return None, "missing_module_pdb_identity"

    identity_dir = f"{target_guid}{target_age:x}"
    candidates = []
    if pdb_file:
        for root in SymbolCacheRoots(symbol_paths):
            candidates.append(root / pdb_file / identity_dir / pdb_file)
            candidates.append(root / pdb_file / identity_dir.upper() / pdb_file)
            candidates.append(root / pdb_file)
    for folder in extra_dirs:
        if folder and pdb_file:
            candidates.append(Path(folder) / pdb_file)
    if pdb_raw:
        candidates.append(Path(pdb_raw))
        if module.get("path"):
            candidates.append(Path(PureWindowsPath(module["path"]).parent) / pdb_file)

    seen = set()
    mismatches = []
    for cand in candidates:
        key = str(cand).lower()
        if key in seen or not cand.is_file():
            continue
        seen.add(key)
        guid, age = ReadPdbIdentity(llvm_pdbutil, cand)
        if guid is None or age is None:
            continue
        if guid == target_guid and age == target_age:
            return cand.resolve(), None
        mismatches.append(f"{cand.name} ({guid}{age:x})")

    if mismatches:
        return None, f"pdb_mismatch: need {identity_dir}, found {mismatches[0]}"
    return None, f"pdb_not_found: {identity_dir}"


def _BuildPublicsIndex(llvm_pdbutil, pdb_path):
    proc = subprocess.run([str(llvm_pdbutil), "dump", "--publics", str(pdb_path)],
                          capture_output=True, text=True, encoding="utf-8", errors="replace",
                          creationflags=kHidden, check=False)
    if proc.returncode != 0:
        return [], []
    entries = []
    pending = None
    for line in proc.stdout.splitlines():
        if pending is not None:
            idx = line.find("addr = ")
            if idx >= 0:
                if "flags = function" in line:
                    rest = line[idx + 7:]
                    colon = rest.find(":")
                    comma = rest.find(",")
                    if colon > 0:
                        sec = rest[:colon].strip()
                        off = rest[colon + 1:comma].strip() if comma > colon else rest[colon + 1:].strip()
                        if sec == "1" and off.isdigit():
                            entries.append((int(off), pending))
                pending = None
            continue
        if "S_PUB32" not in line:
            continue
        start = line.find("] `")
        end = line.rfind("`")
        if start >= 0 and end > start + 3:
            pending = line[start + 3:end]
    entries.sort(key=lambda item: item[0])
    return [rva for rva, _ in entries], [name for _, name in entries]


def _LookupSorted(rvas, names, target_rva, text_va=0x1000):
    adj = target_rva - text_va if rvas and target_rva >= text_va else target_rva
    idx = bisect.bisect_right(rvas, adj) - 1
    if idx >= 0 and 0 <= adj - rvas[idx] <= kMaxDisplacement:
        return names[idx], adj - rvas[idx]
    return None, None


class SymbolResolver:
    """Resolve module+RVA addresses out-of-process with strict PDB identity validation."""

    def __init__(self, cache_dir, symbol_paths=(), extra_dirs=(), llvm_symbolizer=None, llvm_pdbutil=None, offline=True):
        self.cache_dir = Path(cache_dir)
        self.sym_dir = self.cache_dir / "sym"
        self.sym_dir.mkdir(parents=True, exist_ok=True)
        self.symbol_paths = list(symbol_paths)
        self.extra_dirs = [Path(p) for p in extra_dirs if p]
        self.offline = offline
        self.llvm_symbolizer = LocateLlvmTool("llvm-symbolizer.exe", explicit=llvm_symbolizer)
        self.llvm_pdbutil = LocateLlvmTool("llvm-pdbutil.exe", explicit=llvm_pdbutil)
        self.module_reports = {}

    def _CachePath(self, module, suffix=""):
        name = PureWindowsPath(module["name"]).stem
        guid = (module.get("pdb_guid") or "noguid").lower()
        age = f"{module['pdb_age']:x}" if module.get("pdb_age") is not None else "0"
        ts = f"{module['timestamp']:x}" if module.get("timestamp") is not None else "0"
        return self.sym_dir / f"{name}_{guid}_{age}_{ts}{suffix}_v{kResolverVersion}.json"

    def ResolveModules(self, modules_by_name, addresses_by_module):
        resolved = {}
        for mod_name, offsets in sorted(addresses_by_module.items()):
            if not offsets:
                continue
            module = modules_by_name.get(mod_name)
            if not module:
                continue
            entries = self._ResolveModule(mod_name, module, sorted(offsets))
            for rva, item in entries.items():
                resolved[(mod_name, rva)] = item
        return resolved

    def _ResolveModule(self, mod_name, module, offsets):
        cache_path = self._CachePath(module)
        cached = {}
        if cache_path.is_file():
            try:
                raw_cache = json.loads(cache_path.read_text(encoding="utf-8"))
                cached = {int(k, 16): v for k, v in raw_cache.get("entries", {}).items()}
                report = raw_cache.get("report", {})
            except (OSError, ValueError):
                cached, report = {}, {}
        else:
            report = {}

        missing = [rva for rva in offsets if rva not in cached]
        if not missing and report:
            self.module_reports[mod_name] = report
            return {rva: cached[rva] for rva in offsets if rva in cached}

        pdb_path, pdb_error = (None, "llvm-pdbutil unavailable")
        if self.llvm_pdbutil is not None:
            pdb_path, pdb_error = FindMatchingPdb(module, self.llvm_pdbutil, self.symbol_paths, self.extra_dirs)

        images = _CandidateImages(module, self.extra_dirs)
        pe_path = images[0] if images else None
        pe_info = ReadPeInfo(pe_path) if pe_path else None

        entries = dict(cached)
        status = "unknown"
        detail = pdb_error

        if pdb_path is not None and self.llvm_symbolizer is not None and pe_path is not None:
            staged_dir = self.sym_dir / "staged" / f"{PureWindowsPath(mod_name).stem}_{module.get('pdb_guid', '')}{module.get('pdb_age', 0):x}"
            staged_dir.mkdir(parents=True, exist_ok=True)
            staged_pdb = staged_dir / pdb_path.name
            if not staged_pdb.is_file():
                try:
                    os.link(pdb_path, staged_pdb)
                except OSError:
                    shutil.copyfile(pdb_path, staged_pdb)
            staged_pe = staged_dir / pe_path.name
            use_obj = pe_path
            if pe_info and (
                (pe_info.get("pdb_guid") or "").lower() != (module.get("pdb_guid") or "").lower()
                or pe_info.get("pdb_age") != module.get("pdb_age")
            ):
                if PatchCodeView(pe_path, staged_pe, module["pdb_guid"], module["pdb_age"], staged_pdb.name):
                    use_obj = staged_pe
            elif staged_pe != pe_path:
                if not staged_pe.is_file():
                    try:
                        os.link(pe_path, staged_pe)
                    except OSError:
                        shutil.copyfile(pe_path, staged_pe)
                use_obj = staged_pe

            cmd = [
                str(self.llvm_symbolizer), "--dia", "--relative-address",
                "--output-style=JSON", "--functions=linkage", "--inlines", f"--obj={use_obj}",
            ]
            stdin_text = "".join(f"0x{rva:x}\n" for rva in missing)
            proc = subprocess.run(cmd, input=stdin_text, capture_output=True, text=True,
                                  encoding="utf-8", errors="replace", creationflags=kHidden, check=False)
            for line in proc.stdout.splitlines():
                if not line.strip().startswith(("{", "[")):
                    continue
                parsed = json.loads(line)
                items = parsed if isinstance(parsed, list) else [parsed]
                for item in items:
                    syms = item.get("Symbol") or []
                    if not syms:
                        continue
                    rva = int(item["Address"], 16)
                    inlines = []
                    for sym in syms:
                        raw_fn = sym.get("FunctionName") or ""
                        inlines.append({
                            "raw_function": raw_fn,
                            "display_function": CanonicalizeName(raw_fn),
                            "file": sym.get("FileName") or "",
                            "line": int(sym.get("Line") or 0),
                        })
                    primary = next((s for s in inlines if s["raw_function"] or s["file"]), inlines[0])
                    if primary["raw_function"] or primary["file"]:
                        entries[rva] = {
                            "raw_function": primary["raw_function"],
                            "display_function": primary["display_function"],
                            "file": primary["file"],
                            "line": primary["line"],
                            "source": "exact_pdb",
                            "inlines": inlines,
                        }
            unresolved = [rva for rva in missing if rva not in entries]
            if unresolved and self.llvm_pdbutil is not None:
                text_va = pe_info["sections"][0][1] if pe_info and pe_info["sections"] else 0x1000
                pub_rvas, pub_names = _BuildPublicsIndex(self.llvm_pdbutil, staged_pdb)
                for rva in unresolved:
                    name, disp = _LookupSorted(pub_rvas, pub_names, rva, text_va=text_va)
                    if name:
                        fn = f"{name}+0x{disp:x}" if disp else name
                        entries[rva] = {
                            "raw_function": fn,
                            "display_function": CanonicalizeName(name),
                            "file": "",
                            "line": 0,
                            "source": "pdb_public",
                            "inlines": [],
                        }
            status = "exact_pdb"
            detail = str(pdb_path)
        elif pe_info is not None and pe_info.get("exports"):
            ts_match = (not module.get("timestamp")) or pe_info["timestamp"] == module["timestamp"]
            if ts_match:
                exp_rvas = [r for r, _ in pe_info["exports"]]
                exp_names = [n for _, n in pe_info["exports"]]
                for rva in missing:
                    name, disp = _LookupSorted(exp_rvas, exp_names, rva, text_va=0)
                    if name:
                        fn = f"{name}+0x{disp:x}" if disp else name
                        entries[rva] = {
                            "raw_function": fn,
                            "display_function": CanonicalizeName(name),
                            "file": "",
                            "line": 0,
                            "source": "pe_export",
                            "inlines": [],
                        }
                status = "pe_export" if any(rva in entries for rva in missing) else ("pdb_mismatch" if "pdb_mismatch" in (pdb_error or "") else "no_pdb")
            else:
                status = "pdb_mismatch" if "pdb_mismatch" in (pdb_error or "") else "image_mismatch"
                detail = f"{pdb_error}; pe_timestamp_mismatch"
        else:
            status = "pdb_mismatch" if "pdb_mismatch" in (pdb_error or "") else "no_pdb"

        for rva in missing:
            if rva not in entries:
                entries[rva] = {
                    "raw_function": "",
                    "display_function": f"{mod_name}+0x{rva:x}",
                    "file": "",
                    "line": 0,
                    "source": "module_offset",
                    "inlines": [],
                }

        report = {
            "module": mod_name,
            "pdb_guid": module.get("pdb_guid"),
            "pdb_age": module.get("pdb_age"),
            "status": status,
            "detail": detail,
            "offline": self.offline,
            "resolved_exact_pdb": sum(1 for rva in offsets if entries.get(rva, {}).get("source") == "exact_pdb"),
            "resolved_public_or_export": sum(1 for rva in offsets if entries.get(rva, {}).get("source") in ("pdb_public", "pe_export")),
            "total_addresses": len(offsets),
        }
        self.module_reports[mod_name] = report
        cache_payload = {
            "resolver_version": kResolverVersion,
            "report": report,
            "entries": {f"0x{k:x}": v for k, v in sorted(entries.items())},
        }
        cache_path.write_text(json.dumps(cache_payload, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        return {rva: entries[rva] for rva in offsets}
