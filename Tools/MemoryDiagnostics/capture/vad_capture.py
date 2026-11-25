"""Windows L3 virtual memory / VAD / WDDM capture: VirtualQueryEx+WorkingSetEx, GPU info, ETW guard, and CDB extension."""

import ctypes as c
import hashlib
import json
import os
import platform
import re
import shutil
import subprocess
import time
from ctypes import wintypes as w
from pathlib import Path

from analysis.symbols import ReadPeInfo, _RvaToFileOffset
from capture.heap_capture import LocateCdb, LocateDebuggerTool, StopOwnedProcess
from process_info import DependencyBlocked, ReadProcess, UtcNow, VerifyProcess

kHidden = getattr(subprocess, "CREATE_NO_WINDOW", 0)
kPageSize = 4096
kMemCommit = 0x1000
kMemReserve = 0x2000
kMemFree = 0x10000
kMemPrivate = 0x20000
kMemMapped = 0x40000
kMemImage = 0x1000000
kPageWriteCombine = 0x400
kPageNoCache = 0x200
kPageGuard = 0x100

kProtectionNames = {
    0x01: "NoAccess",
    0x02: "ReadOnly",
    0x04: "Read/Write",
    0x08: "WriteCopy",
    0x10: "Execute",
    0x20: "Execute/Read",
    0x40: "Execute/Read/Write",
    0x80: "Execute/WriteCopy",
}
kStateNames = {kMemCommit: "commit", kMemReserve: "reserve", kMemFree: "free"}
kTypeNames = {kMemPrivate: "private", kMemMapped: "mapped", kMemImage: "image"}


class MemoryBasicInformation(c.Structure):
    _fields_ = [
        ("BaseAddress", w.LPVOID),
        ("AllocationBase", w.LPVOID),
        ("AllocationProtect", w.DWORD),
        ("PartitionId", w.WORD),
        ("RegionSize", c.c_size_t),
        ("State", w.DWORD),
        ("Protect", w.DWORD),
        ("Type", w.DWORD),
    ]


class SystemInfo(c.Structure):
    _fields_ = [
        ("wProcessorArchitecture", w.WORD),
        ("wReserved", w.WORD),
        ("dwPageSize", w.DWORD),
        ("lpMinimumApplicationAddress", w.LPVOID),
        ("lpMaximumApplicationAddress", w.LPVOID),
        ("dwActiveProcessorMask", c.c_size_t),
        ("dwNumberOfProcessors", w.DWORD),
        ("dwProcessorType", w.DWORD),
        ("dwAllocationGranularity", w.DWORD),
        ("wProcessorLevel", w.WORD),
        ("wProcessorRevision", w.WORD),
    ]


class WorkingSetExInfo(c.Structure):
    _fields_ = [("VirtualAddress", w.LPVOID), ("Flags", c.c_size_t)]


def DecodeProtection(protect):
    if not protect:
        return "None"
    base = kProtectionNames.get(protect & 0xFF, f"0x{protect & 0xFF:x}")
    mods = []
    if protect & kPageGuard:
        mods.append("Guard")
    if protect & kPageNoCache:
        mods.append("NoCache")
    if protect & kPageWriteCombine:
        mods.append("WriteCombine")
    return "/".join([base, *mods])


def ScanVirtualMemory(pid, identity=None, evidence_id="vad_scan"):
    """Read-only VirtualQueryEx + QueryWorkingSetEx scan returning standardized non-overlapping sub-regions."""
    if os.name != "nt":
        raise DependencyBlocked("Live VirtualQueryEx scan requires Windows.")
    sample_utc = UtcNow()
    latest = ReadProcess(pid)
    if identity is not None:
        VerifyProcess(identity, latest)

    kernel = c.WinDLL("kernel32", use_last_error=True)
    kernel.GetSystemInfo.argtypes = [c.POINTER(SystemInfo)]
    kernel.GetSystemInfo.restype = None
    kernel.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
    kernel.OpenProcess.restype = w.HANDLE
    kernel.VirtualQueryEx.argtypes = [w.HANDLE, w.LPCVOID, c.POINTER(MemoryBasicInformation), c.c_size_t]
    kernel.VirtualQueryEx.restype = c.c_size_t
    kernel.K32QueryWorkingSetEx.argtypes = [w.HANDLE, w.LPVOID, w.DWORD]
    kernel.K32QueryWorkingSetEx.restype = w.BOOL
    kernel.CloseHandle.argtypes = [w.HANDLE]
    kernel.CloseHandle.restype = w.BOOL

    sys_info = SystemInfo()
    kernel.GetSystemInfo(c.byref(sys_info))
    max_addr = int(sys_info.lpMaximumApplicationAddress or 0x7FFFFFFEFFFF)

    # PROCESS_QUERY_INFORMATION | PROCESS_VM_READ
    handle = kernel.OpenProcess(0x0410, False, pid)
    if not handle:
        err = c.get_last_error()
        msg = f"OpenProcess(0x0410) failed for PID {pid}: {c.WinError(err)}"
        if err == 5:
            raise DependencyBlocked(msg)
        raise OSError(msg)

    regions = []
    ws_available = True
    ws_reason = None
    try:
        cursor = 0
        mbi = MemoryBasicInformation()
        mbi_size = c.sizeof(mbi)
        while cursor < max_addr:
            ret = kernel.VirtualQueryEx(handle, c.c_void_p(cursor), c.byref(mbi), mbi_size)
            if ret != mbi_size:
                break
            start = int(mbi.BaseAddress or 0)
            size = int(mbi.RegionSize)
            if size <= 0 or start + size <= cursor:
                break
            cursor = start + size
            if mbi.State == kMemFree:
                continue

            alloc_base = int(mbi.AllocationBase or start)
            state_name = kStateNames.get(mbi.State, f"0x{mbi.State:x}")
            type_name = kTypeNames.get(mbi.Type, "none" if mbi.Type == 0 else f"0x{mbi.Type:x}")
            prot_name = DecodeProtection(mbi.Protect if mbi.State == kMemCommit else mbi.AllocationProtect)
            is_wc = bool(mbi.State == kMemCommit and (mbi.Protect & kPageWriteCombine))
            commit_bytes = size if mbi.State == kMemCommit else 0
            private_bytes = size if (mbi.State == kMemCommit and mbi.Type == kMemPrivate) else 0

            ws_bytes = 0
            if mbi.State == kMemCommit and ws_available:
                pages = size // kPageSize
                if pages > 0:
                    # Query in bounded chunks so large 1+ GiB regions never allocate excessive temporary arrays.
                    chunk_pages = 4096
                    ws_total = 0
                    for offset_pages in range(0, pages, chunk_pages):
                        count = min(chunk_pages, pages - offset_pages)
                        arr = (WorkingSetExInfo * count)()
                        base_chunk = start + offset_pages * kPageSize
                        for idx in range(count):
                            arr[idx].VirtualAddress = base_chunk + idx * kPageSize
                        if not kernel.K32QueryWorkingSetEx(handle, c.byref(arr), c.sizeof(arr)):
                            err = c.get_last_error()
                            ws_available = False
                            ws_reason = f"QueryWorkingSetEx failed: {c.WinError(err)}"
                            ws_bytes = None
                            break
                        ws_total += sum(kPageSize for item in arr if item.Flags & 1)
                    if ws_bytes is not None:
                        ws_bytes = ws_total

            regions.append({
                "address": f"0x{start:016x}",
                "end": f"0x{start + size:016x}",
                "allocation_base": f"0x{alloc_base:016x}",
                "size_bytes": str(size),
                "state": state_name,
                "type": type_name,
                "protection": prot_name,
                "is_write_combine": is_wc,
                "commit_bytes": str(commit_bytes),
                "private_bytes": str(private_bytes),
                "working_set_bytes": str(ws_bytes) if ws_bytes is not None else None,
                "working_set_reason": None if ws_bytes is not None else ws_reason,
                "evidence_id": evidence_id,
                "sample_utc": sample_utc,
            })
        VerifyProcess(latest, ReadProcess(pid))
    finally:
        kernel.CloseHandle(handle)

    return {
        "pid": pid,
        "process": latest,
        "sample_utc": sample_utc,
        "ws_available": ws_available,
        "ws_reason": ws_reason,
        "regions": regions,
    }


def QueryDisplayAdapters():
    """Query local Windows display adapters and driver versions without elevation."""
    if platform.system() != "Windows" or not shutil.which("powershell.exe"):
        return []
    script = "Get-CimInstance Win32_VideoController | Select-Object Name,DriverVersion,AdapterRAM | ConvertTo-Json -Compress"
    try:
        proc = subprocess.run(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", script],
                              capture_output=True, text=True, timeout=5, creationflags=kHidden, check=True)
        raw = json.loads(proc.stdout or "[]")
        items = raw if isinstance(raw, list) else [raw]
        return [
            {
                "name": item.get("Name"),
                "driver_version": item.get("DriverVersion"),
                "adapter_ram_bytes": str(item["AdapterRAM"]) if item.get("AdapterRAM") is not None else None,
            }
            for item in items if isinstance(item, dict)
        ]
    except (OSError, subprocess.SubprocessError, json.JSONDecodeError):
        return []


def ListActiveEtwSessions():
    """Return active Windows ETW trace session names via logman query -ets."""
    if platform.system() != "Windows":
        return []
    proc = subprocess.run(["logman", "query", "-ets"], capture_output=True, text=True,
                          encoding="utf-8", errors="replace", creationflags=kHidden, check=False)
    if proc.returncode != 0:
        return []
    sessions = []
    past_sep = False
    for line in proc.stdout.splitlines():
        if line.startswith("---"):
            past_sep = True
            continue
        if past_sep and line.strip():
            if "command completed" in line.lower():
                break
            name = line.split("Trace")[0].strip() if "Trace" in line else line.strip().split()[0]
            if name:
                sessions.append(name)
    return sessions


def ProbeEtwSessionCapability(session_name, out_etl):
    """Attempt an isolated user-owned ETW session probe without auto-elevation or touching existing sessions."""
    if session_name in ListActiveEtwSessions():
        raise DependencyBlocked(f"ETW session conflict: {session_name!r} already exists; refusing to touch another session.")
    out_etl = Path(out_etl)
    out_etl.parent.mkdir(parents=True, exist_ok=True)
    xperf = LocateDebuggerTool("xperf.exe")
    if xperf is None:
        kits_xperf = Path(os.environ.get("ProgramFiles(x86)", "/nonexistent")) / "Windows Kits/10/Windows Performance Toolkit/xperf.exe"
        xperf = kits_xperf if kits_xperf.is_file() else None
    if xperf is None:
        raise DependencyBlocked("xperf.exe unavailable for ETW tracing.")
    cmd = [str(xperf), "-on", "PROC_THREAD+LOADER+VIRT_ALLOC", "-BufferSize", "1024", "-MinBuffers", "4", "-MaxBuffers", "16",
           "-f", str(out_etl)]
    # Use logman with explicit unique session name rather than global NT Kernel Logger.
    logman_cmd = ["logman", "create", "trace", session_name, "-ets", "-p", "Microsoft-Windows-Kernel-Memory",
                  "-o", str(out_etl), "-max", "32"]
    proc = subprocess.run(logman_cmd, capture_output=True, text=True, encoding="utf-8", errors="replace",
                          creationflags=kHidden, check=False)
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout or "").strip()
        if "0x80070514" in detail or "access" in detail.lower() or "privilege" in detail.lower() or proc.returncode == 5:
            raise DependencyBlocked(f"ETW kernel memory tracing lacks privilege ({detail}). No elevation attempted.")
        raise DependencyBlocked(f"ETW session start blocked ({proc.returncode}): {detail}")
    return {"session_name": session_name, "etl_path": str(out_etl), "cleanup_cmd": f'logman stop "{session_name}" -ets'}


def StopEtwSession(session_name):
    """Stop only the uniquely named ETW session started by this run; emit recovery command if stopping fails."""
    if not session_name:
        return {"stopped": False, "reason": "No session name"}
    proc = subprocess.run(["logman", "stop", session_name, "-ets"], capture_output=True, text=True,
                          encoding="utf-8", errors="replace", creationflags=kHidden, check=False)
    active = ListActiveEtwSessions()
    if proc.returncode == 0 and session_name not in active:
        return {"stopped": True, "session_name": session_name, "recovery_cmd": None}
    return {
        "stopped": False,
        "session_name": session_name,
        "error": (proc.stderr or proc.stdout or "").strip(),
        "recovery_cmd": f'logman stop "{session_name}" -ets',
    }


def _FindVcvars64():
    for root in (
        Path(r"C:\Program Files (x86)\Microsoft Visual Studio"),
        Path(r"C:\Program Files\Microsoft Visual Studio"),
    ):
        if root.is_dir():
            for path in sorted(root.glob("**/VC/Auxiliary/Build/vcvars64.bat"), reverse=True):
                return path
    return None


def _FindDebuggerSdk():
    kits = Path(os.environ.get("ProgramFiles(x86)", "/nonexistent")) / "Windows Kits/10/Debuggers"
    inc = kits / "inc"
    lib = kits / "lib/x64/dbgeng.lib"
    if (inc / "dbgeng.h").is_file() and lib.is_file():
        return inc, lib
    return None, None


def VadProbePrerequisites():
    vcvars = _FindVcvars64()
    inc, lib = _FindDebuggerSdk()
    cdb = LocateCdb()
    return {
        "vcvars64": str(vcvars) if vcvars else None,
        "dbgeng_inc": str(inc) if inc else None,
        "dbgeng_lib": str(lib) if lib else None,
        "cdb": str(cdb) if cdb else None,
        "ready": bool(vcvars and inc and lib and cdb),
    }


def BuildVadProbeDll(cache_dir):
    """Build vad_probe.dll into a content-hashed cache dir so CDB trace runs stay isolated."""
    src = Path(__file__).resolve().parent / "vad_probe.cpp"
    vcvars = _FindVcvars64()
    inc, lib = _FindDebuggerSdk()
    if not vcvars or not inc or not lib:
        raise DependencyBlocked("Visual Studio BuildTools or Windows Debuggers SDK (dbgeng.h / dbgeng.lib) unavailable.")
    digest = hashlib.sha256(src.read_bytes()).hexdigest()[:12]
    out_dir = Path(cache_dir) / f"vad_probe_{digest}"
    dll_path = out_dir / "vad_probe.dll"
    if dll_path.is_file():
        return dll_path
    out_dir.mkdir(parents=True, exist_ok=True)
    build_cmd = out_dir / "build.cmd"
    build_cmd.write_text(
        f'@echo off\r\ncall "{vcvars}"\r\n'
        f'cl /nologo /O2 /MT /EHsc /std:c++20 /W4 /LD /I"{inc}" "{src}" /link "{lib}" /OUT:"{dll_path}"\r\n',
        encoding="utf-8",
    )
    proc = subprocess.run(["cmd.exe", "/c", str(build_cmd)], cwd=out_dir, capture_output=True, text=True, check=False)
    if proc.returncode != 0 or not dll_path.is_file():
        raise OSError(f"Failed to build vad_probe.dll (exit {proc.returncode}): {proc.stdout}\n{proc.stderr}")
    return dll_path


def FindSyscallRetOffset(dll_path, export_name):
    """Locate the `ret` (0xC3) byte offset inside an exported x64 syscall stub instead of hardcoding +0x14."""
    info = ReadPeInfo(dll_path)
    if not info:
        return None
    rva = next((r for r, name in info["exports"] if name == export_name), None)
    if rva is None:
        return None
    file_off = _RvaToFileOffset(info["sections"], rva)
    if file_off is None:
        return None
    data = Path(dll_path).read_bytes()
    stub = data[file_off:file_off + 32]
    # Standard x64 syscall stub: 4c 8b d1 b8 <id> f6 04 25 ... 75 03 0f 05 c3
    idx = stub.find(b"\x0f\x05\xc3")
    if idx >= 0:
        return idx + 2
    ret_idx = stub.find(b"\xc3")
    return ret_idx if 0 < ret_idx < 30 else None


def GenerateCdbTraceScript(script_path, probe_dll, mode="all_private", include_wddm=True, include_virtual=True, stop_after_attach=False):
    """Generate a CDB command script loading vad_probe.dll and hooking verified syscall entry/return pairs."""
    lines = ["sxi eh", f".load {probe_dll}", f"!vad_probe.set_mode {mode}", "!vad_probe.scan_vad process_create"]
    sys_root = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32"
    if include_virtual:
        ntdll = sys_root / "ntdll.dll"
        for fn in ("NtAllocateVirtualMemory", "NtFreeVirtualMemory"):
            ret_off = FindSyscallRetOffset(ntdll, fn)
            lines.append(f'bu ntdll!{fn} "!vad_probe.scan_vad {fn}.enter; gc"')
            if ret_off is not None:
                lines.append(f'bu ntdll!{fn}+0x{ret_off:x} "!vad_probe.scan_vad {fn}.return; gc"')
    if include_wddm:
        win32u = sys_root / "win32u.dll"
        for fn in ("NtGdiDdDDICreateAllocation", "NtGdiDdDDIDestroyAllocation", "NtGdiDdDDIDestroyAllocation2", "NtGdiDdDDIEscape"):
            ret_off = FindSyscallRetOffset(win32u, fn)
            lines.append(f'bu win32u!{fn} "!vad_probe.scan_vad {fn}.enter; gc"')
            if ret_off is not None:
                lines.append(f'bu win32u!{fn}+0x{ret_off:x} "!vad_probe.scan_vad {fn}.return; gc"')
        lines.append('bu win32u!NtGdiDdDDILock2 "r @$t0=@rcx; r @$t1=@$tid; !vad_probe.scan_vad Lock2.enter; gc"')
        if (lock_ret := FindSyscallRetOffset(win32u, "NtGdiDdDDILock2")) is not None:
            lines.append(
                f'bu win32u!NtGdiDdDDILock2+0x{lock_ret:x} '
                '".if (@eax == 0) { .if (@$t1 == @$tid) { .if ($vvalid(@$t0,0x18)) { '
                '.printf \\"WC_LOCK2 %p %x %x\\n\\", poi(@$t0+0x10), dwo(@$t0+4), @$tid } } }; '
                '!vad_probe.scan_vad Lock2.return; gc"'
            )
    lines.append(".echo VP_TRACE_CONFIGURED")
    if not stop_after_attach:
        lines.append("g")
    Path(script_path).write_text("\n".join(lines) + "\n", encoding="utf-8")
    return script_path


def _ExtractTargetPidFromTrace(trace_path):
    text = Path(trace_path).read_text(encoding="utf-8", errors="replace")
    match = re.search(r"\bVP_PROBE_OPEN pid=(\d+)\b", text)
    return int(match.group(1)) if match else None


def RunVadCdbLaunchTrace(
    cdb_path,
    target_cmd,
    trace_log_path,
    script_path,
    probe_dll,
    mode="all_private",
    include_wddm=True,
    include_virtual=True,
    ready_file=None,
    settle_sec=1.5,
    timeout=60.0,
    symbol_path=None,
    env=None,
):
    """Launch an owned target under CDB+vad_probe.dll, scan live VirtualQueryEx+WorkingSetEx, and clean up safely."""
    if platform.system() != "Windows":
        raise DependencyBlocked("Live CDB VAD tracing requires Windows.")
    if not cdb_path or not Path(cdb_path).is_file():
        raise DependencyBlocked("cdb.exe not found. Set --cdb or MEMORYDIAG_CDB.")
    exe = Path(target_cmd[0]).resolve()
    if not exe.is_file():
        raise FileNotFoundError(f"Target executable not found: {exe}")
    if ready_file is not None:
        Path(ready_file).unlink(missing_ok=True)

    GenerateCdbTraceScript(script_path, probe_dll, mode=mode, include_wddm=include_wddm, include_virtual=include_virtual)
    cmd = [str(cdb_path), "-G", "-cf", str(script_path), str(exe), *[str(a) for a in target_cmd[1:]]]
    run_env = {**os.environ, **(env or {})}
    run_env["_NT_SYMBOL_PATH"] = symbol_path if symbol_path is not None else ""
    trace_log_path = Path(trace_log_path)
    trace_log_path.parent.mkdir(parents=True, exist_ok=True)

    cdb_proc = None
    target_identity = None
    scan_result = None
    try:
        with trace_log_path.open("w", encoding="utf-8", errors="replace") as stream:
            cdb_proc = subprocess.Popen(cmd, stdout=stream, stderr=subprocess.STDOUT, env=run_env, creationflags=kHidden)
            deadline = time.monotonic() + timeout
            pid = None
            while time.monotonic() < deadline:
                if cdb_proc.poll() is not None:
                    break
                if pid is None and trace_log_path.is_file():
                    pid = _ExtractTargetPidFromTrace(trace_log_path)
                    if pid is not None:
                        try:
                            info = ReadProcess(pid)
                            if Path(info["exe_path"]).resolve() == exe:
                                target_identity = info
                        except (OSError, DependencyBlocked):
                            pass
                if target_identity is not None:
                    if ready_file is not None:
                        if Path(ready_file).is_file():
                            if settle_sec > 0:
                                time.sleep(settle_sec)
                            break
                    else:
                        time.sleep(max(settle_sec, 0.2))
                        break
                time.sleep(0.05)
            else:
                raise TimeoutError(f"CDB VAD trace timed out after {timeout}s waiting for target readiness.")

            if target_identity is None:
                raise OSError(f"CDB exited or failed before target PID was verified. See {trace_log_path.name}.")
            proc_sample = ReadProcess(target_identity["pid"])
            VerifyProcess(target_identity, proc_sample)
            scan_result = ScanVirtualMemory(target_identity["pid"], identity=target_identity, evidence_id="vad_scan")
            # Ensure buffered trace output flushes before stopping the owned trace session.
            time.sleep(0.2)
    finally:
        cleanup = {}
        if target_identity is not None:
            cleanup["target"] = StopOwnedProcess(target_identity)
        if cdb_proc is not None and cdb_proc.poll() is None:
            cdb_proc.kill()
            cdb_proc.wait()
            cleanup["cdb_stopped"] = True
        elif cdb_proc is not None:
            cdb_proc.wait()
            cleanup["cdb_stopped"] = True

    return {
        "cdb_argv": cmd,
        "process": target_identity,
        "process_counters": proc_sample,
        "scan": scan_result,
        "cleanup": cleanup,
    }
