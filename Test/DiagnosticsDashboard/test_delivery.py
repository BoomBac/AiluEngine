"""M4：完整真实链路、无GPU、大报告与取消的独立交付验收。"""
import argparse
import json
import subprocess
import sys
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
kRoot = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(kRoot / "Tools/DiagnosticsDashboard"))
from bundle import WriteBundle
from report import WriteReports, CancelledError, Table, RenderReport

s_arguments = None


class DeliveryTests(unittest.TestCase):
    def Benchmark(self):
        return json.loads(Path(s_arguments.benchmark).read_text(encoding="utf-8"))["directories"][0]

    def Cli(self, arguments):
        return subprocess.run([sys.executable, "-B", str(kRoot / "Tools/DiagnosticsDashboard/dashboard.py")] + arguments,
                              capture_output=True, timeout=60)

    def test_complete_actual_benchmark_capture_profile_bundle_without_gpu(self):
        output = Path(s_arguments.output) / "real-delivery-report"
        result = self.Cli(["bundle", "--inputs", self.Benchmark(), s_arguments.capture, s_arguments.profile, "--output", str(output)])
        self.assertEqual(result.returncode, 0, result.stderr.decode("utf-8", "replace"))
        value = json.loads((output / "report.json").read_text(encoding="utf-8"))
        self.assertEqual(len(value["documents"]), 3)
        self.assertEqual(json.loads((output / "report-status.json").read_text())["status"], "COMPLETE")
        benchmark = json.loads((output / "00/report.json").read_text(encoding="utf-8"))
        self.assertEqual(benchmark["metadata"]["build"]["configuration"], "Debug")
        self.assertTrue(benchmark["metadata"]["driver"])
        capture = json.loads((output / "01/report.json").read_text(encoding="utf-8"))
        self.assertEqual(capture["status"], "PASS")
        self.assertEqual(len(capture["analyses"]), 3)
        self.assertIn('data-theme="light"', (output / "00/report.light.html").read_text(encoding="utf-8"))
        self.assertIn('data-theme="dark"', (output / "00/report.dark.html").read_text(encoding="utf-8"))
        self.assertIn('file:///F:', (output / "00/report.html").read_text(encoding="utf-8"))
        self.assertIn('Content-Security-Policy', (output / "report.html").read_text(encoding="utf-8"))

    def test_large_profile_full_json_bounded_html(self):
        path = Path(s_arguments.output) / "manual-large-profile.json"
        count = 20000
        value = dict(generator="DiagSessionProfiler", capture=dict(duration_seconds=60, sample_interval_ms=1,
                     target_samples=count, stack_coverage=1), process=dict(name="manual size fixture"),
                     self_by_function=[dict(name="manual_function_" + str(index), samples=1, share=1 / count) for index in range(count)])
        path.write_text(json.dumps(value), encoding="utf-8")
        output = Path(s_arguments.output) / "large-profile-report"
        result = self.Cli(["profile", str(path), "--output", str(output)])
        self.assertEqual(result.returncode, 0, result.stderr.decode("utf-8", "replace"))
        report = json.loads((output / "report.json").read_text(encoding="utf-8"))
        self.assertEqual(len(report["analysis"]["rows"]), count)
        page = (output / "report.html").read_text(encoding="utf-8")
        self.assertIn("显示前 500 / 20000", page)
        self.assertIn("128 KiB", page)
        self.assertLess(len(page), 1_000_000)

    def test_numeric_display_keeps_full_title_and_no_word_break(self):
        original = 22.430093333333332
        table = Table([dict(mean=original, unit="bytes", availability="unavailable", exact_bytes=11717836800)])
        self.assertIn('class="number" title="22.430093333333332">22.430093</td>', table)
        self.assertIn('class="compact">bytes</td>', table)
        self.assertIn('class="compact">unavailable</td>', table)
        self.assertIn('title="11717836800">11717836800</td>', table)
        page = RenderReport(dict(metrics={}))
        self.assertIn('td.number,td.compact{white-space:nowrap;overflow-wrap:normal}', page)
        self.assertIn('th{white-space:nowrap;', page)
        self.assertIn('.table{overflow:auto;', page)

    def test_cli_cancel_before_parse_does_not_create_output(self):
        marker = Path(s_arguments.output) / "cancel.flag"
        marker.touch()
        output = Path(s_arguments.output) / "cancelled-before-parse"
        result = self.Cli(["inspect", self.Benchmark(), "--cancel-file", str(marker), "--output", str(output)])
        self.assertEqual(result.returncode, 130)
        self.assertFalse(output.exists())

    def test_cancel_between_bundle_phases_is_marked(self):
        calls = 0
        def Cancel():
            nonlocal calls
            calls += 1
            if calls == 8:
                raise CancelledError("controlled cancellation")
        output = Path(s_arguments.output) / "cancelled-mid-bundle"
        with self.assertRaises(CancelledError):
            WriteBundle([self.Benchmark(), s_arguments.capture], output, Cancel)
        self.assertEqual(json.loads((output / "report-status.json").read_text())["status"], "CANCELLED")

    def test_keyboard_interrupt_marks_partial_report_cancelled(self):
        calls = 0
        def Interrupt():
            nonlocal calls
            calls += 1
            if calls == 8:
                raise KeyboardInterrupt()
        output = Path(s_arguments.output) / "keyboard-cancelled-bundle"
        with self.assertRaises(KeyboardInterrupt):
            WriteBundle([self.Benchmark(), s_arguments.capture], output, Interrupt)
        self.assertEqual(json.loads((output / "report-status.json").read_text())["status"], "CANCELLED")

    def test_missing_input_and_existing_output_fail_closed(self):
        output = Path(s_arguments.output) / "invalid-report"
        result = self.Cli(["inspect", str(output / "missing.json"), "--output", str(output)])
        self.assertEqual(result.returncode, 2)
        self.assertFalse(output.exists())
        output.mkdir()
        sentinel = output / "keep.txt"
        sentinel.write_text("keep", encoding="utf-8")
        result = self.Cli(["inspect", self.Benchmark(), "--output", str(output)])
        self.assertEqual(result.returncode, 2)
        self.assertEqual(sentinel.read_text(encoding="utf-8"), "keep")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    for field in ("output", "profile", "capture", "benchmark"):
        parser.add_argument("--" + field, required=True)
    s_arguments = parser.parse_args()
    Path(s_arguments.output).mkdir(parents=True, exist_ok=False)
    result = unittest.TextTestRunner(verbosity=2).run(unittest.defaultTestLoader.loadTestsFromTestCase(DeliveryTests))
    (Path(s_arguments.output) / "validation.json").write_text(json.dumps(dict(status="PASS" if result.wasSuccessful() else "FAIL",
        tests=result.testsRun, failures=len(result.failures), errors=len(result.errors), editor_dependency=False, gpu_dependency=False,
        actual_benchmark=s_arguments.benchmark, actual_capture=s_arguments.capture, actual_profile=s_arguments.profile), indent=2), encoding="utf-8")
    sys.exit(0 if result.wasSuccessful() else 1)
