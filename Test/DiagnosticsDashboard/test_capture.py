"""M2：原生受控 capture、真实历史回放及独立 HDR/R8 数值 oracle 分列。"""
import argparse
import hashlib
import json
import struct
import subprocess
import sys
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
kRoot = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(kRoot / "Tools/DiagnosticsDashboard"))
from adapters import AdapterError
from capture import LoadFrameCapture, FilterEvents, ExportDot, ReplayImages
from images import InspectImage
from report import WriteReports

s_arguments = None


def MakeDds(path, format_id, width, height, values, code):
    header = bytearray(148)
    header[:4] = b"DDS "
    struct.pack_into("<I", header, 4, 124)
    struct.pack_into("<II", header, 12, height, width)
    struct.pack_into("<I", header, 28, 1)
    header[84:88] = b"DX10"
    struct.pack_into("<IIIII", header, 128, format_id, 3, 0, 1, 0)
    path.write_bytes(header + struct.pack("<" + code * len(values), *values))


class CaptureTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.native_path = Path(s_arguments.output) / "controlled-native-capture.json"
        result = subprocess.run([s_arguments.native_executable, str(cls.native_path)], capture_output=True, timeout=20)
        if result.returncode:
            raise RuntimeError("native fixture failed: " + result.stderr.decode("utf-8", "replace"))
        sources = ["Tools/DiagnosticsDashboard/native/CaptureFixture.cpp", "Tools/DiagnosticsDashboard/native/CaptureExporter.h",
                   "Engine/Src/Render/FrameDebugger/FrameCaptureSession.cpp", "Engine/Src/Render/FrameDebugger/FrameCaptureWriter.cpp",
                   "Engine/Src/Render/FrameDebugger/FrameCaptureFinalizer.cpp"]
        provenance = dict(origin="controlled public Writer/Finalizer CPU fixture", gpu_execution_observed=False,
                          executable=s_arguments.native_executable,
                          executable_sha256=hashlib.sha256(Path(s_arguments.native_executable).read_bytes()).hexdigest(),
                          source_sha256={path: hashlib.sha256((kRoot / path).read_bytes()).hexdigest() for path in sources})
        (Path(s_arguments.output) / "native-provenance.json").write_text(json.dumps(provenance, indent=2), encoding="utf-8")

    def test_native_public_capture_and_exact_dot_edges(self):
        capture = LoadFrameCapture(self.native_path)
        self.assertEqual(len(capture["events"]), 5)
        self.assertEqual(len(FilterEvents(capture, event_type="draw", state="skipped_pso_not_ready")), 1)
        self.assertEqual(len(FilterEvents(capture, event_type="dispatch", state="executed")), 1)
        self.assertEqual(len(FilterEvents(capture, state="recorded_only")), 2)
        edges = {(edge["source"], edge["target"]) for edge in capture["edges"]}
        self.assertEqual(edges, {("p0", "r7v1"), ("r7v1", "p1"), ("p1", "r7v2")})
        dot = ExportDot(capture)
        self.assertIn("r7v1 -> p1;", dot)
        self.assertIn("p1 -> r7v2;", dot)
        self.assertEqual(capture["barriers"][0]["before"], 1)
        self.assertIsNone(capture["resource_lifetime"])
        self.assertIsNone(capture["physical_allocation_bytes"])
        WriteReports(capture, Path(s_arguments.output) / "native-report")
        (Path(s_arguments.output) / "capture.dot").write_text(dot, encoding="utf-8")

    def test_missing_execution_does_not_become_executed(self):
        value = json.loads(self.native_path.read_text(encoding="utf-8"))
        del value["events"][0]["execution_result"]
        path = Path(s_arguments.output) / "missing-fields.json"
        path.write_text(json.dumps(value), encoding="utf-8")
        capture = LoadFrameCapture(path)
        self.assertEqual(capture["events"][0]["execution_state"], "unavailable")
        value["events"][0]["parent"] = value["events"][0]["id"]
        path.write_text(json.dumps(value), encoding="utf-8")
        with self.assertRaises(AdapterError):
            LoadFrameCapture(path)

    def test_r8_fixture_histogram_channel_pixel(self):
        path = Path(s_arguments.output) / "manual-r8.dds"
        MakeDds(path, 61, 2, 2, [0, 128, 255, 64], "B")
        result = InspectImage(path, pixel=(1, 0), bins=4)
        self.assertEqual(result["selected_pixel"]["values"], dict(r=128))
        self.assertEqual(result["histogram"]["counts"], [2, 1, 0, 1])
        self.assertEqual(result["mean"], 111.75)
        with self.assertRaises(AdapterError):
            InspectImage(path, channel="g")
        with self.assertRaises(AdapterError):
            InspectImage(path, pixel=(2, 0))

    def test_hdr_fixture_preserves_linear_values_and_rejects_nan(self):
        path = Path(s_arguments.output) / "manual-hdr.dds"
        MakeDds(path, 2, 2, 1, [2, -.5, .25, 1, 4, .5, 2, 1], "f")
        result = InspectImage(path, channel="r", pixel=(0, 0))
        self.assertEqual(result["selected_pixel"]["values"], dict(r=2, g=-.5, b=.25, a=1))
        self.assertEqual(result["mean"], 3)
        MakeDds(path, 2, 1, 1, [float("nan"), 0, 0, 1], "f")
        with self.assertRaises(AdapterError):
            InspectImage(path)

    def test_real_historical_capture_replay(self):
        result = ReplayImages(s_arguments.capture, channel="r", pixel=(10, 10))
        self.assertEqual(result["status"], "PASS", result["failures"])
        self.assertEqual(len(result["analyses"]), 3)
        for frame in result["analyses"]:
            histogram = frame["image"]["histogram"]
            self.assertEqual(sum(histogram["counts"]), 896 * 512)
            self.assertEqual(frame["image"]["selected_pixel"]["x"], 10)
        WriteReports(result, Path(s_arguments.output) / "real-replay-report")

    def test_cli_capture_filters_and_dot(self):
        output = Path(s_arguments.output) / "filtered-cli"
        result = subprocess.run([sys.executable, "-B", str(kRoot / "Tools/DiagnosticsDashboard/dashboard.py"), "capture",
            str(self.native_path), "--resource-handle", "7", "--pass-query", "ReadWrite", "--event-type", "draw", "--state",
            "skipped_pso_not_ready", "--output", str(output)], capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr.decode("utf-8", "replace"))
        value = json.loads((output / "report.json").read_text(encoding="utf-8"))
        self.assertEqual(len(value["selected_events"]), 1)
        self.assertEqual(len(value["passes"]), 1)
        self.assertEqual(len(value["edges"]), 2)
        self.assertNotIn("p0 [", (output / "capture.dot").read_text(encoding="utf-8"))
        self.assertIn("parent/depth", (output / "report.html").read_text(encoding="utf-8"))

    def test_corrupt_and_unsupported_images(self):
        path = Path(s_arguments.output) / "corrupt.dds"
        path.write_bytes(b"DDS ")
        with self.assertRaises(AdapterError):
            InspectImage(path)
        MakeDds(path, 999, 1, 1, [0], "B")
        with self.assertRaises(AdapterError):
            InspectImage(path)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", required=True)
    parser.add_argument("--profile", required=True)
    parser.add_argument("--capture", required=True)
    parser.add_argument("--native-executable", required=True)
    s_arguments = parser.parse_args()
    Path(s_arguments.output).mkdir(parents=True, exist_ok=False)
    result = unittest.TextTestRunner(verbosity=2).run(unittest.defaultTestLoader.loadTestsFromTestCase(CaptureTests))
    (Path(s_arguments.output) / "validation.json").write_text(json.dumps(dict(status="PASS" if result.wasSuccessful() else "FAIL",
        tests=result.testsRun, failures=len(result.failures), errors=len(result.errors), actual_capture=s_arguments.capture,
        native_capture="controlled fixture; no GPU execution", image_fixtures="manual independent HDR/R8 oracle"), indent=2), encoding="utf-8")
    sys.exit(0 if result.wasSuccessful() else 1)
