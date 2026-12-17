"""Transport tests use a subprocess MCP fixture, never an Editor or a direct pipe."""
import concurrent.futures
import json
import os
from pathlib import Path
import sys
import tempfile
import time
import unittest

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from ailu.transport import McpError, McpTransport


def FakeServer():
    for line in sys.stdin:
        request = json.loads(line)
        if "id" not in request:
            continue
        method = request["method"]
        if method == "initialize":
            result = {"protocolVersion": "2024-11-05"}
        elif method == "tools/list":
            result = {"tools": [{"name": "scene.query"}]}
        else:
            name = request["params"]["name"]
            if name == "slow":
                time.sleep(10)
            if name == "truncated":
                sys.stdout.write('{"jsonrpc":')
                sys.stdout.flush()
                return
            if name == "wrong_id":
                request["id"] += 1
            if name == "denied":
                result = {"isError": True, "structuredContent": {
                    "error": {"code": "permission_denied", "message": "Denied", "details": {"grant": "safe_write"}},
                    "request_id": 37
                }}
            else:
                result = {"isError": False, "structuredContent": {"name": name, "args": request["params"]["arguments"]},
                          "content": [{"type": "image", "data": "YWJj", "mimeType": "image/png"}]}
        print(json.dumps({"jsonrpc": "2.0", "id": request["id"], "result": result}), flush=True)


class TransportTests(unittest.TestCase):
    def setUp(self):
        root = Path(os.environ.get("AILU_TEST_ARTIFACTS", "F:/AiluEngine/TestArtifacts/game-creation-toolkit/m1"))
        root.mkdir(parents=True, exist_ok=True)
        self._temporary = tempfile.TemporaryDirectory(dir=root)
        self.addCleanup(self._temporary.cleanup)
        self._project = Path(self._temporary.name).resolve()
        self._session_path = self._project / ".ailu" / "editor_session.json"
        self._session_path.parent.mkdir()
        self._session = {"pid": os.getpid(), "session_id": "session-1", "pipe_name": "pipe-1",
                         "project_path": str(self._project)}
        self._session_path.write_text(json.dumps(self._session), encoding="utf-8")
        self._trace = self._project / "trace.jsonl"
        self._runner = [sys.executable, "-B", str(Path(__file__).resolve()), "--fake"]

    def Connect(self, timeout=5):
        return McpTransport(self._project, self._runner, timeout=timeout, trace_path=self._trace)

    def testIdentityAndSerialCalls(self):
        with self.Connect() as transport:
            self.assertIn("scene.query", transport.tools)
            with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
                values = list(pool.map(lambda i: transport.Call("scene.query", {"index": i}), range(12)))
            self.assertEqual([v["args"]["index"] for v in values], list(range(12)))
            raw = transport.CallRaw("capture")
            self.assertEqual(raw["content"][0]["data"], "YWJj")
        records = [json.loads(line) for line in self._trace.read_text(encoding="utf-8").splitlines()]
        ids = [r["request"]["id"] for r in records if "id" in r["request"]]
        self.assertEqual(ids, list(range(1, len(ids) + 1)))
        self.assertEqual(records[-1]["response"]["result"]["content"][0]["encoded_bytes"], 4)

    def testSessionReplacementStopsCalls(self):
        with self.Connect() as transport:
            before = self._trace.read_bytes()
            self._session["session_id"] = "session-2"
            self._session_path.write_text(json.dumps(self._session), encoding="utf-8")
            with self.assertRaises(McpError) as caught:
                transport.Call("write")
            self.assertEqual(caught.exception.code, "session_changed")
            self.assertEqual(before, self._trace.read_bytes())
            with self.assertRaises(McpError):
                transport.Call("write")

    def testWrongProjectAndDeadPid(self):
        for change in ({"project_path": str(self._project.parent)}, {"pid": 2147483647}):
            with self.subTest(change=change):
                self._session_path.write_text(json.dumps({**self._session, **change}), encoding="utf-8")
                with self.assertRaises(McpError) as caught:
                    with self.Connect():
                        pass
                self.assertEqual(caught.exception.code, "session_invalid")

    def testPermissionErrorPreserved(self):
        with self.Connect() as transport:
            with self.assertRaises(McpError) as caught:
                transport.Call("denied")
            self.assertEqual(caught.exception.code, "permission_denied")
            self.assertEqual(caught.exception.details, {"grant": "safe_write"})
            self.assertEqual(caught.exception.request_id, 37)
            self.assertEqual(transport.Call("scene.query")["name"], "scene.query")

    def testTransportFailuresDisableConnection(self):
        for name, code in (("slow", "transport_timeout"), ("truncated", "transport_error"), ("wrong_id", "protocol_error")):
            with self.subTest(name=name):
                with self.Connect(timeout=60) as transport:
                    transport._timeout = 2
                    with self.assertRaises(McpError) as caught:
                        transport.Call(name)
                    self.assertEqual(caught.exception.code, code)
                    with self.assertRaises(McpError) as closed:
                        transport.Call("write")
                    self.assertEqual(closed.exception.code, "transport_closed")


if __name__ == "__main__":
    if "--fake" in sys.argv:
        FakeServer()
    else:
        unittest.main()
