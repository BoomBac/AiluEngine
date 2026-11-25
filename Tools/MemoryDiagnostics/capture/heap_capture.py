"""Windows heap capture backend: owned UST launch, UMDH, non-invasive dump, and offline CDB walk."""

import ctypes as c
import os
import platform
import re
import shutil
import subprocess
import time
from ctypes import wintypes as w
from pathlib import Path

from process_info import DependencyBlocked, ReadProcess, VerifyProcess

kHidden = getattr(subprocess, "CREATE_NO_WINDOW", 0)
kUstFlag = 0x1000  # FLG_USER_STACK_TRACE_DB in PEB.NtGlobalFlag (offset 0xbc on x64)
kTargetPidRe = re.compile(r"AILU_TARGET_PID=(\d+)")
kPebFlagRe = re.compile(r"^[0-9a-f`]+\s+([0-9a-f]+)\s*$", re.IGNORECASE | re.MULTILINE)


def _ReadPeMachine(path):
    try:
        with Path(path).open("rb") as file:
            dos = file.read(0x40)
            if len(dos) < 0x40 or dos[:2] != b"MZ":
                return 0
            pe_offset = int.from_bytes(dos[0x3C:0x40], "little")
            if pe_offset <= 0:
                return 0
            file.seek(pe_offset)
            pe = file.read(6)
            return int.from_bytes(pe[4:6], "little") if len(pe) == 6 and pe[:4] == b"PE\x00\x00" else 0
    except OSError:
        return 0


def _FirstX64(candidates):
    fallback = None
    for candidate in candidates:
        if not candidate:
            continue
        path = Path(candidate).expanduser()
        if not path.is_file():
            continue
        resolved = path.resolve()
        if _ReadPeMachine(resolved) == 0x8664:
            return resolved
        fallback = fallback or resolved
    return fallback


def LocateDebuggerTool(tool_name, explicit=None, env_var=None):
    override = explicit or (os.environ.get(env_var) if env_var else None)
    if override:
        path = Path(override).expanduser().resolve()
        return path if path.is_file() else None
    exe = tool_name if tool_name.lower().endswith((".exe", ".dll")) else f"{tool_name}.exe"
    kits = Path(os.environ.get("ProgramFiles(x86)", "/nonexistent")) / "Windows Kits"
    candidates = [kits / "10/Debuggers/x64" / exe]
    if kits.is_dir():
        for child in sorted(kits.iterdir(), reverse=True):
            candidates.append(child / "Debuggers/x64" / exe)
    candidates.append(shutil.which(exe))
    return _FirstX64(candidates)


def LocateLlvmTool(tool_name, explicit=None):
    override = explicit
    if override:
        path = Path(override).expanduser().resolve()
        return path if path.is_file() else None
    exe = tool_name if tool_name.lower().endswith(".exe") else f"{tool_name}.exe"
    candidates = []
    for env_name in ("MEMORYDIAG_LLVM_BIN", "DIAGSESSION_LLVM_BIN"):
        if root := os.environ.get(env_name):
            candidates.append(Path(root) / exe)
    for pf in (os.environ.get("ProgramFiles", ""), os.environ.get("ProgramFiles(x86)", "")):
        if not pf:
            continue
        vs_root = Path(pf) / "Microsoft Visual Studio"
        if vs_root.is_dir():
            for llvm_bin in vs_root.glob("**/VC/Tools/Llvm/x64/bin/" + exe):
                candidates.append(llvm_bin)
            for llvm_bin in vs_root.glob("**/VC/Tools/Llvm/**/bin/" + exe):
                candidates.append(llvm_bin)
        candidates.append(Path(pf) / "LLVM/bin" / exe)
    candidates.append(shutil.which(exe))
    return _FirstX64(candidates)


def LocateCdb(explicit=None):
    return LocateDebuggerTool("cdb.exe", explicit=explicit, env_var="MEMORYDIAG_CDB")


def LocateUmdh(explicit=None):
    return LocateDebuggerTool("umdh.exe", explicit=explicit, env_var="MEMORYDIAG_UMDH")


def StopOwnedProcess(identity, timeout_sec=5.0):
    """Terminate an owned process only after verifying PID, creation time, and executable path."""
    if os.name != "nt" or not identity or not isinstance(identity.get("pid"), int):
        return {"terminated": False, "reason": "No owned Windows process identity"}
    pid = identity["pid"]
    try:
        latest = ReadProcess(pid)
        VerifyProcess(identity, latest)
    except (OSError, DependencyBlocked) as exc:
        return {"terminated": False, "reason": f"Process already exited or changed identity: {exc}"}
    kernel = c.WinDLL("kernel32", use_last_error=True)
    kernel.OpenProcess.argtypes = [w.DWORD, w.BOOL, w.DWORD]
    kernel.OpenProcess.restype = w.HANDLE
    kernel.TerminateProcess.argtypes = [w.HANDLE, w.UINT]
    kernel.TerminateProcess.restype = w.BOOL
    kernel.WaitForSingleObject.argtypes = [w.HANDLE, w.DWORD]
    kernel.WaitForSingleObject.restype = w.DWORD
    kernel.CloseHandle.argtypes = [w.HANDLE]
    kernel.CloseHandle.restype = w.BOOL
    handle = kernel.OpenProcess(0x00100001 | 0x1000, False, pid)
    if not handle:
        return {"terminated": False, "reason": f"OpenProcess failed: {c.WinError(c.get_last_error())}"}
    try:
        if not kernel.TerminateProcess(handle, 124):
            return {"terminated": False, "reason": f"TerminateProcess failed: {c.WinError(c.get_last_error())}"}
        kernel.WaitForSingleObject(handle, int(timeout_sec * 1000))
        return {"terminated": True, "reason": None}
    finally:
        kernel.CloseHandle(handle)


def _VerifyUstInCdbLaunchLog(text):
    pid_match = kTargetPidRe.search(text)
    if not pid_match:
        raise RuntimeError("CDB UST launch did not report AILU_TARGET_PID")
    pid = int(pid_match.group(1))
    flag_values = [int(m.group(1), 16) for m in kPebFlagRe.finditer(text)]
    if not any((val & kUstFlag) == kUstFlag for val in flag_values):
        raise RuntimeError("CDB UST launch failed to verify NtGlobalFlag 0x1000 in PEB")
    if "quit:" not in text:
        raise RuntimeError("CDB UST launch did not detach cleanly (missing quit:)")
    return pid


def LaunchWithUst(cdb_path, target_cmd, log_path, timeout=30.0, env=None, ready_file=None, ready_delay_sec=0.5, cwd=None):
    """Launch an isolated target via CDB, set PEB NtGlobalFlag |= 0x1000 (UST), and detach cleanly."""
    if platform.system() != "Windows":
        raise DependencyBlocked("Live heap launch requires Windows.")
    if not cdb_path or not Path(cdb_path).is_file():
        raise DependencyBlocked("cdb.exe not found. Set --cdb or MEMORYDIAG_CDB.")
    exe = Path(target_cmd[0]).resolve()
    if not exe.is_file():
        raise FileNotFoundError(f"Target executable not found: {exe}")
    if ready_file is not None:
        Path(ready_file).unlink(missing_ok=True)
    cdb_script = '.printf "AILU_TARGET_PID=%d\\n", @$tpid; r @$peb; ed @$peb+0xbc (dwo(@$peb+0xbc)|0x1000); dd @$peb+0xbc L1; qd'
    cmd = [str(cdb_path), "-xe", "cpr", "-c", cdb_script, str(exe), *[str(a) for a in target_cmd[1:]]]
    run_env = {**os.environ, **(env or {})}
    run_env.setdefault("_NT_SYMBOL_PATH", "")
    log_path = Path(log_path)
    log_path.parent.mkdir(parents=True, exist_ok=True)
    # Write directly to a log file instead of PIPE so the detached target inheriting stdio does not block CDB exit detection.
    with log_path.open("w", encoding="utf-8", errors="replace") as stream:
        child = subprocess.Popen(cmd, stdout=stream, stderr=subprocess.STDOUT, env=run_env,
                                 cwd=str(cwd) if cwd else None, creationflags=kHidden)
        deadline = time.monotonic() + timeout
        returncode = None
        while time.monotonic() < deadline:
            returncode = child.poll()
            if returncode is not None:
                break
            time.sleep(0.05)
        if returncode is None:
            child.kill()
            child.wait()
            raise TimeoutError(f"CDB UST launch timed out after {timeout}s. See {log_path.name}.")
    stdout = log_path.read_text(encoding="utf-8", errors="replace")
    pid = None
    identity = None
    try:
        if returncode != 0:
            raise OSError(f"CDB UST launch exited with code {returncode}. See {log_path.name}.")
        pid = _VerifyUstInCdbLaunchLog(stdout)
        identity = ReadProcess(pid)
        if Path(identity["exe_path"]).resolve() != exe:
            raise OSError(f"Launched PID {pid} executable {identity['exe_path']} does not match {exe}")
        if ready_file is not None:
            deadline = time.monotonic() + timeout
            ready_path = Path(ready_file)
            while time.monotonic() < deadline:
                VerifyProcess(identity, ReadProcess(pid))
                if ready_path.is_file():
                    break
                time.sleep(0.05)
            else:
                raise TimeoutError(f"Target PID {pid} did not produce ready file {ready_path} within {timeout}s")
        elif ready_delay_sec > 0:
            time.sleep(ready_delay_sec)
            VerifyProcess(identity, ReadProcess(pid))
        return {"pid": pid, "identity": identity, "cdb_argv": cmd, "ust_verified": True}
    except BaseException:
        if identity is not None:
            StopOwnedProcess(identity)
        raise


def RunUmdh(umdh_path, pid, identity, out_path, log_path, timeout=60.0, symbol_path=None, allow_no_ust=False):
    """Capture a live UMDH stack snapshot for a verified PID."""
    if not umdh_path or not Path(umdh_path).is_file():
        raise DependencyBlocked("umdh.exe not found. Set --umdh or MEMORYDIAG_UMDH.")
    VerifyProcess(identity, ReadProcess(pid))
    out_path = Path(out_path)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    cmd = [str(umdh_path), f"-p:{pid}", f"-f:{out_path}"]
    run_env = dict(os.environ)
    run_env["_NT_SYMBOL_PATH"] = symbol_path if symbol_path is not None else ""
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                            encoding="utf-8", errors="replace", env=run_env, creationflags=kHidden)
    try:
        stdout, _ = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        stdout, _ = proc.communicate()
        Path(log_path).write_text(stdout or "", encoding="utf-8")
        raise TimeoutError(f"UMDH timed out after {timeout}s. See {Path(log_path).name}.")
    Path(log_path).write_text(stdout or "", encoding="utf-8")
    if proc.returncode != 0:
        if "didn't find any allocations that have stacks collected" in (stdout or ""):
            if allow_no_ust:
                VerifyProcess(identity, ReadProcess(pid))
                return {"argv": cmd, "bytes": 0, "ust_stacks_present": False}
            raise DependencyBlocked(
                f"Target PID {pid} has no UST stack traces enabled at startup. "
                "Use `memory_diag.py run --level 2 --target heap` or pass `--freeze --authorize-freeze`."
            )
        raise OSError(f"UMDH exited with code {proc.returncode}. See {Path(log_path).name}.")
    if not out_path.is_file() or out_path.stat().st_size == 0:
        raise OSError(f"UMDH produced no output at {out_path}")
    VerifyProcess(identity, ReadProcess(pid))
    text = out_path.read_text(encoding="utf-8-sig", errors="replace")
    has_traces = "BackTrace" in text
    return {"argv": cmd, "bytes": out_path.stat().st_size, "ust_stacks_present": has_traces}


def _ProcessCpuTicks(identity):
    sample = ReadProcess(identity["pid"])
    VerifyProcess(identity, sample)
    return sample


def RunFrozenDump(cdb_path, pid, identity, dump_path, log_path, timeout=120.0, symbol_path=None, authorize_freeze=False):
    """Non-invasive full-memory dump with watchdog timeout and guaranteed detach/cleanup reporting."""
    if not authorize_freeze:
        raise DependencyBlocked("Frozen dump requires explicit --authorize-freeze authorization.")
    if not cdb_path or not Path(cdb_path).is_file():
        raise DependencyBlocked("cdb.exe not found. Set --cdb or MEMORYDIAG_CDB.")
    VerifyProcess(identity, ReadProcess(pid))
    dump_path = Path(dump_path)
    dump_path.parent.mkdir(parents=True, exist_ok=True)
    escaped_dump = str(dump_path).replace('"', '\\"')
    cmd = [str(cdb_path), "-pv", "-p", str(pid), "-c", f'r @$peb; .dump /ma "{escaped_dump}"; q']
    run_env = dict(os.environ)
    run_env["_NT_SYMBOL_PATH"] = symbol_path if symbol_path is not None else ""
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                            encoding="utf-8", errors="replace", env=run_env, creationflags=kHidden)
    timed_out = False
    clean_detach = False
    target_alive_after = False
    stdout = ""
    try:
        try:
            stdout, _ = proc.communicate(timeout=timeout)
        except subprocess.TimeoutExpired:
            timed_out = True
            proc.kill()
            stdout, _ = proc.communicate()
            raise TimeoutError(f"CDB non-invasive freeze/dump timed out after {timeout}s. See {Path(log_path).name}.")
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.communicate()
            Path(log_path).write_text(stdout or "", encoding="utf-8")
            clean_detach = (not timed_out) and ("quit:" in (stdout or ""))
            try:
                VerifyProcess(identity, _ProcessCpuTicks(identity))
                target_alive_after = True
            except (OSError, DependencyBlocked):
                target_alive_after = False
        if proc.returncode != 0:
            raise OSError(f"CDB dump exited with code {proc.returncode}. See {Path(log_path).name}.")
        if "Dump successfully written" not in stdout or not dump_path.is_file():
            raise OSError(f"CDB dump did not confirm successful write. See {Path(log_path).name}.")
        return {"argv": cmd, "dump_bytes": dump_path.stat().st_size, "clean_detach": clean_detach,
                "target_alive_after": target_alive_after, "timed_out": timed_out}
    except BaseException:
        # Attach metadata on exception for manifest/validation auditing without masking the failure.
        raise


def RunOfflineHeapWalk(cdb_path, dump_path, heap_bases, out_path, timeout=180.0, symbol_path=None):
    """Run offline !heap -s / !heap -hl against a saved minidump."""
    if not cdb_path or not Path(cdb_path).is_file():
        raise DependencyBlocked("cdb.exe not found for offline heap walk.")
    dump_path = Path(dump_path)
    if not dump_path.is_file():
        raise FileNotFoundError(f"Dump file not found: {dump_path}")
    commands = ["!heap -s"]
    for base in heap_bases:
        addr = f"{base:x}" if isinstance(base, int) else str(base).lower().removeprefix("0x")
        commands.append(f"!heap -s {addr}")
        commands.append(f"!heap -hl {addr}")
    commands.append("q")
    cmd = [str(cdb_path), "-z", str(dump_path), "-c", "; ".join(commands)]
    run_env = dict(os.environ)
    if symbol_path is not None:
        run_env["_NT_SYMBOL_PATH"] = symbol_path
    proc = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                            encoding="utf-8", errors="replace", env=run_env, creationflags=kHidden)
    try:
        stdout, _ = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        stdout, _ = proc.communicate()
        Path(out_path).write_text(stdout or "", encoding="utf-8")
        raise TimeoutError(f"Offline CDB heap walk timed out after {timeout}s.")
    Path(out_path).write_text(stdout or "", encoding="utf-8")
    if proc.returncode != 0:
        raise OSError(f"Offline CDB heap walk exited with code {proc.returncode}.")
    if not any(line.strip() == "quit:" for line in stdout.splitlines()):
        raise OSError("Offline CDB heap walk did not reach quit:")
    return {"argv": cmd, "bytes": Path(out_path).stat().st_size}
