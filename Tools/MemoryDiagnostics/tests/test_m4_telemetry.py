import ctypes
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import unittest

kToolRoot = Path(__file__).resolve().parents[1]
if str(kToolRoot) not in sys.path:
    sys.path.insert(0, str(kToolRoot))

from capture.engine_ipc import InvokeAutomationPipe

kRepoRoot = kToolRoot.parents[1]
kCli = kToolRoot / "memory_diag.py"
_env_bin = os.environ.get("AILU_TEST_BIN_DIR")
kSmokeExe = next(
    (
        p / "MemoryTelemetrySmoke.exe"
        for p in (
            *( [Path(_env_bin)] if _env_bin else [] ),
            kRepoRoot / "artifacts/out/test/bin/x64/debug",
            Path("F:/AiluEngine/artifacts/out/test/bin/x64/debug"),
        )
        if (p / "MemoryTelemetrySmoke.exe").is_file()
    ),
    Path("F:/AiluEngine/artifacts/out/test/bin/x64/debug/MemoryTelemetrySmoke.exe"),
)


class MockAutomationPipeServer:
    """Minimal framed Win32 named pipe server mimicking EditorAutomationPipeServer."""

    def __init__(self, responses):
        self.pipe_name = f"\\\\.\\pipe\\ailu_m4_test_{os.getpid()}_{id(self)}"
        self.responses = responses
        self.requests = []
        self._ready = threading.Event()
        self._stop = False
        self._thread = threading.Thread(target=self._serve, daemon=True)

    def __enter__(self):
        self._thread.start()
        if not self._ready.wait(timeout=5):
            raise TimeoutError("Mock named pipe failed to initialize")
        return self

    def __exit__(self, exc_type, exc, tb):
        self._stop = True
        self._thread.join(timeout=2)

    def _serve(self):
        k32 = ctypes.windll.kernel32
        PIPE_ACCESS_DUPLEX = 0x00000003
        PIPE_TYPE_BYTE = 0x00000000
        PIPE_WAIT = 0x00000000
        PIPE_READMODE_BYTE = 0x00000000
        INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
        k32.CreateNamedPipeW.argtypes = [
            ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint32,
            ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p,
        ]
        k32.CreateNamedPipeW.restype = ctypes.c_void_p
        k32.ConnectNamedPipe.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
        k32.ConnectNamedPipe.restype = ctypes.c_int
        k32.ReadFile.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32), ctypes.c_void_p]
        k32.ReadFile.restype = ctypes.c_int
        k32.WriteFile.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32), ctypes.c_void_p]
        k32.WriteFile.restype = ctypes.c_int
        k32.CloseHandle.argtypes = [ctypes.c_void_p]

        pipe = k32.CreateNamedPipeW(self.pipe_name, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 65536, 65536, 0, None)
        self._ready.set()
        if pipe is None or pipe == INVALID_HANDLE_VALUE:
            return
        try:
            k32.ConnectNamedPipe(pipe, None)
            hdr = (ctypes.c_ubyte * 4)()
            read_n = ctypes.c_uint32(0)
            if not k32.ReadFile(pipe, hdr, 4, ctypes.byref(read_n), None) or read_n.value != 4:
                return
            req_len = int.from_bytes(bytes(hdr), "little")
            buf = (ctypes.c_ubyte * req_len)()
            if not k32.ReadFile(pipe, buf, req_len, ctypes.byref(read_n), None) or read_n.value != req_len:
                return
            req = json.loads(bytes(buf).decode("utf-8"))
            self.requests.append(req)
            method = req.get("method")
            payload_value = self.responses.get(method)
            if callable(payload_value):
                payload_value = payload_value(req.get("arguments") or {})
            reply = json.dumps({"request_id": req.get("request_id", 1), "success": True, "data": payload_value}).encode("utf-8")
            frame = len(reply).to_bytes(4, "little") + reply
            written = ctypes.c_uint32(0)
            k32.WriteFile(pipe, frame, len(frame), ctypes.byref(written), None)
        finally:
            k32.CloseHandle(pipe)


class M4EngineTelemetryTests(unittest.TestCase):
    def test_disconnected_status_gracefully_falls_back(self):
        proc = subprocess.run(
            [sys.executable, str(kCli), "status", "--pid", str(os.getpid()), "--pipe-name", r"\\.\pipe\nonexistent_ailu_m4_pipe", "--json"],
            capture_output=True, text=True, check=True,
        )
        data = json.loads(proc.stdout)
        self.assertEqual(data["pid"], os.getpid())
        self.assertIn("engine_telemetry", data)
        self.assertFalse(data["engine_telemetry"]["connected"])
        self.assertTrue(bool(data["engine_telemetry"]["reason"]))

    def test_mock_pipe_status_and_release_null_reason_contract(self):
        release_stats = {
            "frame": 42,
            "build_config": "Release",
            "allocator": {
                "available": True,
                "detailed_tracking_available": False,
                "detailed_unavailable_reason": "Per-allocation tracking is disabled in non-Debug builds",
            },
            "dxgi": {"available": True, "local_budget_bytes": 2147483648, "local_current_usage_bytes": 134217728},
            "pools": [{"name": "FrameResource.TexturePool", "used_bytes": 1024, "capacity_bytes": 2048, "fence_pending": True}],
        }
        with MockAutomationPipeServer({"memory.stats": release_stats}) as server:
            proc = subprocess.run(
                [sys.executable, str(kCli), "status", "--pid", str(os.getpid()), "--pipe-name", server.pipe_name, "--json"],
                capture_output=True, text=True, check=True,
            )
            data = json.loads(proc.stdout)
        self.assertTrue(data["engine_telemetry"]["connected"])
        engine = data["engine_telemetry"]["result"]
        self.assertEqual(engine["build_config"], "Release")
        self.assertFalse(engine["allocator"]["detailed_tracking_available"])
        self.assertTrue(bool(engine["allocator"]["detailed_unavailable_reason"]))

    def test_inventory_pipe_export_writes_bounded_output(self):
        with tempfile.TemporaryDirectory() as tmp:
            inv_out = Path(tmp) / "inv.json"

            def handle_inv(args):
                target = Path(args["output_path"])
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_text(json.dumps({"summary": {"alive_count": 1, "unique_native_backing_bytes": 4096}, "gpu_resources": []}), encoding="utf-8")
                return {"exported": True, "output_path": str(target), "summary": {"alive_count": 1}}

            with MockAutomationPipeServer({"memory.inventory": handle_inv}) as server:
                resp = InvokeAutomationPipe(server.pipe_name, "memory.inventory", {"output_path": str(inv_out), "max_entries": 10})
            self.assertTrue(resp["connected"])
            self.assertTrue(resp["result"]["exported"])
            self.assertTrue(inv_out.is_file())


if __name__ == "__main__":
    unittest.main()
