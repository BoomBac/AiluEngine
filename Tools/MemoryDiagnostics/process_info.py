"""Windows process identity and process memory counters."""

import ctypes as c
import os
from ctypes import wintypes as w
from datetime import datetime, timedelta, timezone


class DependencyBlocked(RuntimeError):
    pass


class FileTime(c.Structure):
    _fields_ = [("low", w.DWORD), ("high", w.DWORD)]


class MemoryCounters(c.Structure):
    _fields_ = [("size", w.DWORD), ("page_faults", w.DWORD)] + [(name, c.c_size_t) for name in (
        "peak_working_set", "working_set", "peak_paged_pool", "paged_pool", "peak_nonpaged_pool", "nonpaged_pool",
        "pagefile_usage", "peak_pagefile_usage", "private_commit")]


def UtcNow():
    return datetime.now(timezone.utc).isoformat()


def FormatFileTime(value):
    ticks = (int(value.high) << 32) | int(value.low)
    seconds, fraction = divmod(ticks, 10_000_000)
    moment = datetime(1601, 1, 1, tzinfo=timezone.utc) + timedelta(seconds=seconds)
    return f"{moment:%Y-%m-%dT%H:%M:%S}.{fraction:07d}Z"


def RaiseWinError(operation, pid):
    code = c.get_last_error()
    message = f"{operation} failed for PID {pid}: {c.WinError(code)}"
    if code == 5:
        raise DependencyBlocked(message)
    raise OSError(message)


def ReadProcess(pid):
    if os.name != "nt":
        raise DependencyBlocked("Live process counters require Windows. Offline import and report remain available.")
    if not 0 < pid < 2 ** 32:
        raise ValueError("PID must be a positive Win32 process ID")
    kernel = c.WinDLL("kernel32", use_last_error=True)
    for name, result, arguments in (
        ("OpenProcess", w.HANDLE, [w.DWORD, w.BOOL, w.DWORD]),
        ("CloseHandle", w.BOOL, [w.HANDLE]),
        ("GetProcessTimes", w.BOOL, [w.HANDLE] + [c.POINTER(FileTime)] * 4),
        ("QueryFullProcessImageNameW", w.BOOL, [w.HANDLE, w.DWORD, w.LPWSTR, c.POINTER(w.DWORD)]),
        ("K32GetProcessMemoryInfo", w.BOOL, [w.HANDLE, c.POINTER(MemoryCounters), w.DWORD]),
    ):
        func = getattr(kernel, name)
        func.restype = result
        func.argtypes = arguments
    handle = kernel.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not handle:
        RaiseWinError("OpenProcess", pid)
    try:
        created, exited, system, user = (FileTime() for _ in range(4))
        if not kernel.GetProcessTimes(handle, c.byref(created), c.byref(exited), c.byref(system), c.byref(user)):
            RaiseWinError("GetProcessTimes", pid)
        if exited.low or exited.high:
            raise OSError(f"PID {pid} exited")
        path = c.create_unicode_buffer(32768)
        length = w.DWORD(len(path))
        if not kernel.QueryFullProcessImageNameW(handle, 0, path, c.byref(length)):
            RaiseWinError("QueryFullProcessImageNameW", pid)
        counters = MemoryCounters()
        counters.size = c.sizeof(counters)
        if not kernel.K32GetProcessMemoryInfo(handle, c.byref(counters), counters.size):
            RaiseWinError("GetProcessMemoryInfo", pid)
        return {"pid": pid, "creation_time_utc": FormatFileTime(created), "exe_path": path.value,
                "sample_utc": UtcNow(), "bytes": {"private_commit": str(counters.private_commit), "working_set": str(counters.working_set),
                                                   "peak_working_set": str(counters.peak_working_set)}}
    finally:
        kernel.CloseHandle(handle)


def VerifyProcess(expected, latest):
    keys = ("pid", "creation_time_utc", "exe_path")
    if any(expected[key] != latest[key] for key in keys):
        raise OSError(f"PID {expected['pid']} identity changed during capture")
