"""Optional Win32 named-pipe client for reading AiluEngine telemetry."""

import ctypes
import json
import os
from pathlib import Path
import time

kPipeErrorMessage = "Editor automation pipe unavailable; falling back to OS-only telemetry"


def DiscoverSessionPipe(session_file=None):
    candidates = []
    if session_file:
        candidates.append(Path(session_file))
    elif env_session := os.environ.get("AILU_AUTOMATION_SESSION"):
        candidates.append(Path(env_session))
    for path in candidates:
        if not path.is_file():
            continue
        try:
            data = json.loads(path.read_text(encoding="utf-8-sig"))
        except (OSError, json.JSONDecodeError):
            continue
        if pipe_name := data.get("pipe_name"):
            return pipe_name, str(path)
    return None, None


def InvokeAutomationPipe(pipe_name, method, arguments=None, timeout_ms=2000):
    if os.name != "nt":
        return {"connected": False, "reason": "Named-pipe telemetry client requires Windows", "result": None}
    if not pipe_name:
        return {"connected": False, "reason": kPipeErrorMessage, "result": None}

    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    GENERIC_READ = 0x80000000
    GENERIC_WRITE = 0x40000000
    OPEN_EXISTING = 3
    INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value

    k32.WaitNamedPipeW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32]
    k32.WaitNamedPipeW.restype = ctypes.c_int
    k32.CreateFileW.argtypes = [
        ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p,
        ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p,
    ]
    k32.CreateFileW.restype = ctypes.c_void_p
    k32.ReadFile.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32), ctypes.c_void_p]
    k32.ReadFile.restype = ctypes.c_int
    k32.WriteFile.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32), ctypes.c_void_p]
    k32.WriteFile.restype = ctypes.c_int
    k32.CloseHandle.argtypes = [ctypes.c_void_p]

    # The server closes/recreates its single pipe instance between requests; connect races are transient.
    deadline = time.monotonic() + max(0, timeout_ms) / 1000.0
    operation, error = "WaitNamedPipeW", 0
    while True:
        remaining_ms = int((deadline - time.monotonic()) * 1000)
        if remaining_ms <= 0:
            return {"connected": False, "reason": f"{operation} connection timed out for {pipe_name} (last winerror={error})", "result": None}
        operation = "WaitNamedPipeW"
        if k32.WaitNamedPipeW(pipe_name, remaining_ms):
            operation = "CreateFileW"
            handle = k32.CreateFileW(pipe_name, GENERIC_READ | GENERIC_WRITE, 0, None, OPEN_EXISTING, 0, None)
            if handle is not None and handle != INVALID_HANDLE_VALUE:
                break
        error = ctypes.get_last_error()
        if error not in (2, 231):  # ERROR_FILE_NOT_FOUND / ERROR_PIPE_BUSY only.
            return {"connected": False, "reason": f"{operation} failed for {pipe_name} (winerror={error})", "result": None}
        time.sleep(min(0.002, max(0.0, deadline - time.monotonic())))

    try:
        req = json.dumps(
            {
                "request_id": int(time.time() * 1000) & 0x7FFFFFFF,
                "method": method,
                "arguments": arguments or {},
                "caller": "memory_diag",
            },
            ensure_ascii=False,
        ).encode("utf-8")
        frame = len(req).to_bytes(4, "little") + req
        written = ctypes.c_uint32(0)
        if not k32.WriteFile(handle, frame, len(frame), ctypes.byref(written), None) or written.value != len(frame):
            return {"connected": False, "reason": "Failed writing request frame to automation pipe", "result": None}

        size_buf = (ctypes.c_ubyte * 4)()
        read_bytes = ctypes.c_uint32(0)
        if not k32.ReadFile(handle, size_buf, 4, ctypes.byref(read_bytes), None) or read_bytes.value != 4:
            return {"connected": False, "reason": "Failed reading response length from automation pipe", "result": None}
        payload_len = int.from_bytes(bytes(size_buf), "little")
        if payload_len <= 0 or payload_len > 16 * 1024 * 1024:
            return {"connected": False, "reason": f"Invalid response length {payload_len}", "result": None}

        payload = bytearray()
        while len(payload) < payload_len:
            chunk = (ctypes.c_ubyte * (payload_len - len(payload)))()
            got = ctypes.c_uint32(0)
            if not k32.ReadFile(handle, chunk, payload_len - len(payload), ctypes.byref(got), None) or got.value == 0:
                return {"connected": False, "reason": "Truncated response payload from automation pipe", "result": None}
            payload.extend(bytes(chunk)[:got.value])

        response = json.loads(payload.decode("utf-8-sig"))
        if not response.get("success", False):
            err = response.get("error") or {}
            return {
                "connected": True,
                "reason": err.get("message") or err.get("code") or "Automation method returned failure",
                "result": response,
            }
        return {"connected": True, "reason": None, "result": response.get("data")}
    except (OSError, ValueError, json.JSONDecodeError) as exc:
        return {"connected": False, "reason": f"Engine pipe communication failed: {exc}", "result": None}
    finally:
        k32.CloseHandle(handle)
