from __future__ import annotations

import ctypes
import json
import os
import struct
import threading
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Any

kPipePrefix = "\\\\.\\pipe\\"
kDefaultTimeoutSeconds = 20.0
kConnectTimeoutSeconds = 5.0
kMaxMessageBytes = 16 * 1024 * 1024
kProcessQueryLimitedInformation = 0x1000
kStillActive = 259
kGenericRead = 0x80000000
kGenericWrite = 0x40000000
kOpenExisting = 3

_win32Kernel32: Any = None
_win32Kernel32Lock = threading.Lock()


class AiluPipeError(RuntimeError):
    def __init__(self, code: str, message: str) -> None:
        super().__init__(message)
        self.code = code
        self.message = message


@dataclass(frozen=True)
class EditorSession:
    pid: int
    session_id: str
    pipe_name: str
    project_path: str
    editor_version: str


def getKernel32() -> Any:
    global _win32Kernel32
    if _win32Kernel32 is not None:
        return _win32Kernel32
    with _win32Kernel32Lock:
        if _win32Kernel32 is not None:
            return _win32Kernel32
        if os.name != "nt":
            raise AiluPipeError("unsupported_platform", "Ailu Editor Named Pipe transport requires Windows")
        from ctypes import wintypes

        kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        kernel32.OpenProcess.restype = wintypes.HANDLE
        kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
        kernel32.CloseHandle.restype = wintypes.BOOL
        kernel32.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
        kernel32.GetExitCodeProcess.restype = wintypes.BOOL
        kernel32.WaitNamedPipeW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD]
        kernel32.WaitNamedPipeW.restype = wintypes.BOOL
        kernel32.CreateFileW.argtypes = [
            wintypes.LPCWSTR,
            wintypes.DWORD,
            wintypes.DWORD,
            wintypes.LPVOID,
            wintypes.DWORD,
            wintypes.DWORD,
            wintypes.HANDLE,
        ]
        kernel32.CreateFileW.restype = wintypes.HANDLE
        kernel32.WriteFile.argtypes = [
            wintypes.HANDLE,
            wintypes.LPCVOID,
            wintypes.DWORD,
            ctypes.POINTER(wintypes.DWORD),
            wintypes.LPVOID,
        ]
        kernel32.WriteFile.restype = wintypes.BOOL
        kernel32.ReadFile.argtypes = [
            wintypes.HANDLE,
            wintypes.LPVOID,
            wintypes.DWORD,
            ctypes.POINTER(wintypes.DWORD),
            wintypes.LPVOID,
        ]
        kernel32.ReadFile.restype = wintypes.BOOL
        kernel32.PeekNamedPipe.argtypes = [
            wintypes.HANDLE,
            wintypes.LPVOID,
            wintypes.DWORD,
            ctypes.POINTER(wintypes.DWORD),
            ctypes.POINTER(wintypes.DWORD),
            ctypes.POINTER(wintypes.DWORD),
        ]
        kernel32.PeekNamedPipe.restype = wintypes.BOOL
        _win32Kernel32 = kernel32
    return _win32Kernel32


def invalidHandleValue() -> int:
    return int(ctypes.c_void_p(-1).value or 0)


def isProcessAlive(pid: int) -> bool:
    if pid <= 0:
        return False
    if os.name != "nt":
        try:
            os.kill(pid, 0)
            return True
        except OSError:
            return False
    kernel32 = getKernel32()
    handle = kernel32.OpenProcess(kProcessQueryLimitedInformation, False, pid)
    if not handle or int(handle) in (0, invalidHandleValue()):
        return False
    try:
        exit_code = ctypes.c_ulong(0)
        if not kernel32.GetExitCodeProcess(handle, ctypes.byref(exit_code)):
            return False
        return int(exit_code.value) == kStillActive
    finally:
        kernel32.CloseHandle(handle)


def normalizePathKey(path: Path) -> str:
    return os.path.normcase(str(path.resolve(strict=False)))


def resolveProjectRoot(projectInput: str | Path) -> Path:
    raw = Path(projectInput)
    if raw.is_file():
        if raw.suffix.lower() != ".ailuproject":
            raise AiluPipeError("project_not_configured", "Configured Ailu project path must be a project directory or .ailuproject file")
        root = raw.parent.resolve()
    elif raw.is_dir():
        root = raw.resolve()
    elif raw.suffix.lower() == ".ailuproject":
        root = raw.parent.resolve()
    else:
        root = raw.resolve()
    if not root.is_dir():
        raise AiluPipeError("project_not_configured", "Configured Ailu project directory was not found")
    return root


def readSessionFile(path: Path) -> EditorSession | None:
    try:
        if path.stat().st_size > 64 * 1024:
            return None
        payload = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError):
        return None
    if not isinstance(payload, dict):
        return None
    pipe_name = payload.get("pipe_name")
    if not isinstance(pipe_name, str) or not pipe_name.strip():
        return None
    pid_value = payload.get("pid")
    if isinstance(pid_value, bool) or not isinstance(pid_value, int):
        return None
    session_id = payload.get("session_id")
    project_path = payload.get("project_path")
    editor_version = payload.get("editor_version")
    if not isinstance(session_id, str):
        session_id = ""
    if not isinstance(project_path, str):
        project_path = ""
    if not isinstance(editor_version, str):
        editor_version = ""
    return EditorSession(
        pid=pid_value,
        session_id=session_id,
        pipe_name=pipe_name.strip(),
        project_path=project_path,
        editor_version=editor_version,
    )


def findEditorSession(projectInput: str | Path) -> EditorSession:
    project_root = resolveProjectRoot(projectInput)
    expected_key = normalizePathKey(project_root)
    current = project_root
    lastError: AiluPipeError | None = None
    while True:
        session_file = current / ".ailu" / "editor_session.json"
        if session_file.exists():
            session = readSessionFile(session_file)
            if session is not None:
                if not session.project_path:
                    lastError = AiluPipeError("editor_session_invalid", "Editor session file does not contain project_path")
                elif normalizePathKey(Path(session.project_path)) != expected_key:
                    lastError = AiluPipeError("editor_session_mismatch", "Editor session belongs to a different project")
                elif not isProcessAlive(session.pid):
                    lastError = AiluPipeError("editor_session_stale", "Editor session process is no longer running")
                else:
                    return session
        parent = current.parent
        if parent == current:
            break
        current = parent
    if lastError is not None:
        raise lastError
    raise AiluPipeError("editor_session_not_found", "No editor session was found for the configured Ailu project")


class AiluPipeClient:
    def __init__(self, projectPath: str | Path, timeoutSeconds: float = kDefaultTimeoutSeconds) -> None:
        self._project_path = str(projectPath)
        self._timeout_seconds = max(0.1, min(float(timeoutSeconds), 25.0))
        self._lock = threading.Lock()
        self._handle: Any = None
        self._next_request_id = 0

    def _closeLocked(self) -> None:
        handle = self._handle
        self._handle = None
        if handle is not None:
            try:
                getKernel32().CloseHandle(handle)
            except Exception:
                pass

    def close(self) -> None:
        with self._lock:
            self._closeLocked()

    def _connectLocked(self, deadline: float) -> None:
        self._closeLocked()
        session = findEditorSession(self._project_path)
        pipe_name = session.pipe_name
        if not pipe_name.lower().startswith(kPipePrefix.lower()):
            bare_name = pipe_name.lstrip("\\")
            if not bare_name or "\\" in bare_name or "/" in bare_name:
                raise AiluPipeError("editor_session_invalid", "Editor session contains an invalid pipe name")
            pipe_name = kPipePrefix + bare_name
        kernel32 = getKernel32()
        connect_deadline = min(deadline, time.monotonic() + kConnectTimeoutSeconds)
        while True:
            remaining = connect_deadline - time.monotonic()
            if remaining <= 0:
                break
            wait_ms = max(1, int(min(0.1, remaining) * 1000.0))
            if kernel32.WaitNamedPipeW(pipe_name, wait_ms):
                handle = kernel32.CreateFileW(
                    pipe_name,
                    kGenericRead | kGenericWrite,
                    0,
                    None,
                    kOpenExisting,
                    0,
                    None,
                )
                if handle and int(handle) not in (0, invalidHandleValue()):
                    self._handle = handle
                    return
            sleep_seconds = min(0.02, max(0.0, connect_deadline - time.monotonic()))
            if sleep_seconds > 0:
                time.sleep(sleep_seconds)
        raise AiluPipeError("editor_not_connected", "The Ailu editor automation pipe is not reachable")

    def _writeAll(self, handle: Any, data: bytes, deadline: float) -> None:
        kernel32 = getKernel32()
        offset = 0
        while offset < len(data):
            if time.monotonic() >= deadline:
                raise AiluPipeError("request_timeout", "Timed out while sending a request to the Ailu editor")
            remaining = data[offset:]
            buffer = ctypes.create_string_buffer(remaining)
            written = ctypes.c_ulong(0)
            ok = kernel32.WriteFile(
                handle,
                ctypes.cast(buffer, ctypes.c_void_p),
                len(remaining),
                ctypes.byref(written),
                None,
            )
            if not ok or written.value == 0:
                raise AiluPipeError("transport_error", "Lost connection to the Ailu editor while writing a request")
            offset += int(written.value)

    def _readSome(self, handle: Any, count: int) -> bytes:
        kernel32 = getKernel32()
        buffer = ctypes.create_string_buffer(count)
        received = ctypes.c_ulong(0)
        ok = kernel32.ReadFile(
            handle,
            ctypes.cast(buffer, ctypes.c_void_p),
            count,
            ctypes.byref(received),
            None,
        )
        if not ok or received.value == 0:
            raise AiluPipeError("transport_error", "Lost connection to the Ailu editor while reading a response")
        return buffer.raw[: int(received.value)]

    def _readExact(self, handle: Any, count: int, deadline: float) -> bytes:
        kernel32 = getKernel32()
        result = bytearray()
        while len(result) < count:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise AiluPipeError("request_timeout", "Timed out waiting for the Ailu editor response")
            available = ctypes.c_ulong(0)
            if not kernel32.PeekNamedPipe(handle, None, 0, None, ctypes.byref(available), None):
                raise AiluPipeError("transport_error", "Lost connection to the Ailu editor while waiting for a response")
            if available.value == 0:
                time.sleep(min(0.01, remaining))
                continue
            chunk_size = min(int(available.value), count - len(result))
            result.extend(self._readSome(handle, chunk_size))
        return bytes(result)

    def _invokeLocked(self, method: str, arguments: dict[str, Any]) -> dict[str, Any]:
        deadline = time.monotonic() + self._timeout_seconds
        self._connectLocked(deadline)
        self._next_request_id += 1
        request_id = self._next_request_id
        request = {
            "request_id": request_id,
            "method": method,
            "arguments": arguments,
            "context": {"caller": "mcp", "interactive": False},
        }
        payload = json.dumps(request, ensure_ascii=True, separators=(",", ":")).encode("utf-8")
        if len(payload) > kMaxMessageBytes:
            raise AiluPipeError("invalid_argument", "Request exceeds the Ailu editor pipe message limit")
        frame = struct.pack("<I", len(payload)) + payload
        handle = self._handle
        try:
            self._writeAll(handle, frame, deadline)
            header = self._readExact(handle, 4, deadline)
            length = struct.unpack("<I", header)[0]
            if length > kMaxMessageBytes:
                raise AiluPipeError("transport_error", "Ailu editor returned an oversized pipe message")
            body = self._readExact(handle, length, deadline)
            response = json.loads(body.decode("utf-8"))
        except AiluPipeError:
            self._closeLocked()
            raise
        except (OSError, UnicodeDecodeError, json.JSONDecodeError):
            self._closeLocked()
            raise AiluPipeError("transport_error", "Ailu editor returned an invalid pipe response") from None
        if not isinstance(response, dict):
            self._closeLocked()
            raise AiluPipeError("transport_error", "Ailu editor returned an invalid pipe response")
        response_id = response.get("request_id")
        if response_id is not None and int(response_id) != request_id:
            self._closeLocked()
            raise AiluPipeError("transport_error", "Ailu editor returned a mismatched request id")
        return response

    def invoke(self, method: str, arguments: dict[str, Any] | None = None, write: bool = False) -> dict[str, Any]:
        del write
        with self._lock:
            return self._invokeLocked(method, arguments or {})
