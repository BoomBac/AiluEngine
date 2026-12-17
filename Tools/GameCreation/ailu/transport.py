"""Serial, bounded MCP stdio connection to one explicitly selected Editor session."""
import ctypes
import json
import math
import os
from pathlib import Path
import queue
import subprocess
import threading
import time


kMaxMessageBytes = 24 * 1024 * 1024


class McpError(RuntimeError):
    def __init__(self, code, message, details=None, request_id=None, raw=None):
        super().__init__(f"{code}: {message}")
        self._code = code
        self._details = details
        self._request_id = request_id
        self._raw = raw

    @property
    def code(self):
        return self._code

    @property
    def details(self):
        return self._details

    @property
    def request_id(self):
        return self._request_id

    @property
    def raw(self):
        return self._raw


def _ProcessAlive(pid):
    if not isinstance(pid, int) or isinstance(pid, bool) or not 0 < pid < 2 ** 32:
        return False
    if os.name == "nt":
        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel.OpenProcess.argtypes = [ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32]
        kernel.OpenProcess.restype = ctypes.c_void_p
        kernel.WaitForSingleObject.argtypes = [ctypes.c_void_p, ctypes.c_uint32]
        kernel.CloseHandle.argtypes = [ctypes.c_void_p]
        handle = kernel.OpenProcess(0x00100000, False, pid)  # SYNCHRONIZE
        if not handle:
            return False
        try:
            return kernel.WaitForSingleObject(handle, 0) == 258  # WAIT_TIMEOUT
        finally:
            kernel.CloseHandle(handle)
    try:
        os.kill(pid, 0)
        return True
    except OSError:
        return False


class McpTransport:
    """One sidecar and one Editor identity. A transport failure requires a new connection."""

    def __init__(self, project, runner, timeout=60, trace_path=None, stderr=None):
        if not project or not runner or isinstance(runner, str) or not math.isfinite(timeout) or timeout <= 0:
            raise ValueError("Explicit project, runner argv and positive timeout are required")
        self._project = Path(project).resolve()
        if self._project.suffix.lower() == ".ailuproject":
            self._project = self._project.parent
        self._session_path = self._project / ".ailu" / "editor_session.json"
        self._runner = list(runner)
        self._timeout = timeout
        self._trace_path = Path(trace_path) if trace_path else None
        self._stderr = stderr
        self._worker = None
        self._session = None
        self._process = None
        self._lock = threading.RLock()
        self._next_id = 1
        self._closed = False
        self._tools = {}

    @property
    def tools(self):
        return self._tools

    def _ReadSession(self):
        try:
            if self._session_path.stat().st_size > 65536:
                raise ValueError("session descriptor too large")
            session = json.loads(self._session_path.read_text(encoding="utf-8-sig"))
            path = Path(session["project_path"]).resolve()
            if path.suffix.lower() == ".ailuproject":
                path = path.parent
            if path != self._project or not session.get("session_id") or not session.get("pipe_name"):
                raise ValueError("project or session identity mismatch")
            if not _ProcessAlive(session.get("pid")):
                raise ValueError("Editor process is not running")
            return session
        except (OSError, ValueError, TypeError, KeyError) as error:
            raise McpError("session_invalid", str(error)) from error

    def _CheckSession(self):
        session = self._ReadSession()
        if self._session is not None and any(
            session.get(key) != self._session.get(key) for key in ("pid", "session_id", "pipe_name", "project_path")
        ):
            raise McpError("session_changed", "Editor session changed; create a new connection")
        return session

    def _Start(self):
        if self._closed:
            raise McpError("transport_closed", "Create a new connection")
        if self._process is not None:
            return
        try:
            self._session = self._CheckSession()
            self._process = subprocess.Popen(
                [*self._runner, "--project", str(self._project)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                stderr=self._stderr, bufsize=-1, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)
            )
            result = self._Exchange("initialize", {
                "protocolVersion": "2024-11-05", "capabilities": {}, "clientInfo": {"name": "ailu-game-creation", "version": "1"}
            })
            if result.get("protocolVersion") != "2024-11-05":
                raise McpError("protocol_error", "Unsupported MCP protocol version")
            self._Exchange(None, {"method": "notifications/initialized"})
            catalog = self._Exchange("tools/list", {})
            self._tools = {tool["name"]: tool for tool in catalog["tools"]}
        except Exception:
            self.Close()
            raise

    def _Trace(self, record):
        if self._trace_path:
            with self._trace_path.open("a", encoding="utf-8") as stream:
                stream.write(json.dumps(record, ensure_ascii=False, allow_nan=False) + "\n")

    def _TraceFailure(self, request, started, error):
        try:
            self._Trace({"request": request, "error": error, "outcome": "unknown",
                         "elapsed_ms": (time.monotonic() - started) * 1000})
        except (OSError, ValueError):
            pass  # Preserve the original transport failure.

    def _Exchange(self, method, parameters):
        self._CheckSession()
        request = {"jsonrpc": "2.0"}
        if method is None:
            request.update(parameters)
        else:
            request.update(id=self._next_id, method=method, params=parameters)
            self._next_id += 1
        payload = (json.dumps(request, ensure_ascii=False, allow_nan=False) + "\n").encode("utf-8")
        if len(payload) > kMaxMessageBytes:
            raise McpError("request_too_large", "MCP request exceeds byte limit")
        results = queue.Queue(maxsize=1)
        process = self._process
        started = time.monotonic()

        def Exchange():
            try:
                process.stdin.write(payload)
                process.stdin.flush()
                if method is None:
                    results.put((None, None))
                    return
                line = process.stdout.readline(kMaxMessageBytes + 1)
                if not line or len(line) > kMaxMessageBytes or not line.endswith(b"\n"):
                    raise ValueError("MCP response closed, truncated or too large")
                results.put((json.loads(line), None))
            except Exception as error:
                results.put((None, error))

        worker = threading.Thread(target=Exchange, daemon=True)
        self._worker = worker
        worker.start()
        try:
            response, error = results.get(timeout=self._timeout)
            if error:
                raise McpError("transport_error", str(error)) from error
            if method is not None:
                if not isinstance(response, dict) or response.get("id") != request["id"] or response.get("jsonrpc") != "2.0":
                    raise McpError("protocol_error", "Unexpected MCP response identity")
                if "error" in response or not isinstance(response.get("result"), dict):
                    raise McpError("protocol_error", str(response.get("error", "Missing result")))
            # Images can be large; traces retain transport identity and sizes without storing base64.
            trace_response = response
            if response and method == "tools/call":
                result = response.get("result", {})
                trace_response = {"id": response.get("id"), "result": {
                    "isError": result.get("isError"), "structuredContent": result.get("structuredContent"),
                    "content": [item if item.get("type") != "image" else {
                        "type": "image", "mimeType": item.get("mimeType"), "encoded_bytes": len(item.get("data", ""))
                    } for item in result.get("content", [])]
                }}
            self._Trace({"request": request, "response": trace_response, "elapsed_ms": (time.monotonic() - started) * 1000})
            return response.get("result") if response else None
        except queue.Empty as error:
            self._TraceFailure(request, started, "transport_timeout")
            self.Close()
            raise McpError("transport_timeout", "Request outcome unknown; inspect Editor state before retrying") from error
        except BaseException as error:
            self._TraceFailure(request, started, str(error))
            self.Close()
            raise

    def Request(self, method, parameters=None):
        with self._lock:
            try:
                self._Start()
                return self._Exchange(method, parameters or {})
            except McpError:
                self.Close()
                raise

    def CallRaw(self, method, arguments=None):
        with self._lock:
            result = self.Request("tools/call", {"name": method, "arguments": arguments or {}})
            error = (result.get("structuredContent") or {}).get("error") or {}
            if result.get("isError") and error.get("code") in ("timeout", "transport_error", "editor_not_connected"):
                self.Close()  # The Editor may still be completing this request.
            return result

    def Call(self, method, arguments=None):
        result = self.CallRaw(method, arguments)
        if result.get("isError"):
            structured = result.get("structuredContent") or {}
            error = structured.get("error") or {}
            content = result.get("content") or []
            message = error.get("message") or (content[0].get("text", "") if content else "Tool failed")
            raise McpError(error.get("code", "tool_error"), message, error.get("details"), structured.get("request_id"), result)
        structured = result.get("structuredContent")
        if structured is not None:
            return structured
        content = result.get("content") or []
        texts = [item["text"] for item in content if item.get("type") == "text"]
        if len(texts) != 1:
            raise McpError("protocol_error", "Expected one text result")
        return json.loads(texts[0])

    def Close(self):
        with self._lock:
            self._closed = True
            process = self._process
            if process is None:
                return
            self._process = None
            if process.poll() is None:
                process.kill()
            process.wait(timeout=10)
            if self._worker is not None:
                self._worker.join(timeout=2)
            # Buffered stream close can block while another thread owns its lock.
            if self._worker is None or not self._worker.is_alive():
                for stream in (process.stdin, process.stdout):
                    try:
                        stream.close()
                    except OSError:
                        pass

    def __enter__(self):
        with self._lock:
            self._Start()
        return self

    def __exit__(self, exc_type, exc_value, traceback):
        self.Close()
