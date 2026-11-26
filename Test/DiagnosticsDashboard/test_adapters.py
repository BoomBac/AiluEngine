"""S7 M0 adapters 的独立回归入口；所有生成 fixture 位于显式证据目录。"""
import argparse
import copy
import json
import sys
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "Tools/DiagnosticsDashboard"))
import adapters

kArguments = None


class AdapterTests(unittest.TestCase):
    def Write(self, name, value):
        path = Path(kArguments.output) / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(value), encoding="utf-8")
        return path

    def Profile(self):
        return dict(generator="DiagSessionProfiler", capture=dict(duration_seconds=2, sample_interval_ms=1,
                    target_samples=20, stack_coverage=.5), process=dict(name="test"), self_by_function=[], inclusive_by_function=[])

    def test_unknown_truncated_nan_and_empty(self):
        for text in ('{"schema_version":99}', '{"a":', '{"a":NaN}', '[]', '{}'):
            path = Path(kArguments.output) / 'invalid.json'
            path.write_text(text, encoding="utf-8")
            with self.assertRaises((adapters.AdapterError, ValueError)):
                adapters.Load(path)

    def test_profile_missing_identity_is_not_dashboard_sha(self):
        path = self.Write("profile.json", self.Profile())
        result = adapters.Load(path)
        self.assertIsNone(result["metadata"]["measured_git_sha"])
        self.assertIsNone(result["metadata"]["build"])
        self.assertEqual(result, adapters.Load(path))
        self.assertEqual(result["capture"]["sample_interval_ms"], 1)

    def test_future_profile_rejected(self):
        value = self.Profile()
        value["schema_version"] = 2
        with self.assertRaises(adapters.AdapterError):
            adapters.Load(self.Write("future.json", value))

    def test_profile_required_fields(self):
        value = self.Profile()
        del value["capture"]["target_samples"]
        with self.assertRaises(adapters.AdapterError):
            adapters.Load(self.Write("missing.json", value))

    def test_benchmark_units_and_missing_values(self):
        root = Path(kArguments.output) / "benchmark"
        self.Write("benchmark/run.json", dict(schema_version=1, case=dict(id="manual-minimal-fixture"), git_sha="measured-fixture-sha"))
        metric = dict(unit="ms", scope="queue elapsed including gaps", source="manual fixture", availability="available",
                      mean=1.25, min=1, max=2, p50=1.2, p95=1.9, p99=2)
        summary = dict(schema_version=1, status="PASS", metrics=dict(queue=metric,
                       missing=dict(unit="bytes", scope="gpu usage", source="manual fixture", availability="unavailable")))
        path = self.Write("benchmark/summary.json", summary)
        result = adapters.Load(root)
        self.assertEqual(result["metrics"]["queue"]["statistics"]["mean"], 1.25)
        self.assertIsNone(result["metrics"]["missing"]["statistics"]["mean"])
        self.assertEqual(result["metadata"]["measured_git_sha"], "measured-fixture-sha")
        summary["metrics"]["queue"]["unit"] = "us"
        self.Write("benchmark/summary.json", summary)
        with self.assertRaises(adapters.AdapterError):
            adapters.Load(root)

    def test_payload_traversal_and_symlink_resolution(self):
        with self.assertRaises(adapters.AdapterError):
            adapters.ResolvePayload(Path(kArguments.output) / "capture.json", "../foreign.png")
        with self.assertRaises(adapters.AdapterError):
            adapters.ResolvePayload(Path(kArguments.output) / "capture.json", "C:/Windows/win.ini")

    def test_driver_preserved_and_missing(self):
        self.assertEqual(adapters.Metadata(dict(hardware=dict(driver="32.0.16.1742")))["driver"], "32.0.16.1742")
        self.assertIsNone(adapters.Metadata(dict(hardware={}))['driver'])
        self.assertIsNone(adapters.Metadata()['driver'])

    def test_explicit_unit_conversion_preserves_source(self):
        result = adapters.ConvertUnit(1250, "us", "ms")
        self.assertEqual(result, dict(source_value=1250, source_unit="us", value=1.25, unit="ms"))
        self.assertEqual(adapters.ConvertUnit(1024 ** 2, "bytes", "MiB")["value"], 1)
        self.assertEqual(adapters.ConvertUnit(1000, "ms", "s")["value"], 1)
        with self.assertRaises(adapters.AdapterError):
            adapters.ConvertUnit(1, "ms", "bytes")

    def test_real_frozen_profile(self):
        result = adapters.Load(kArguments.profile)
        self.assertEqual(result["capture"]["target_samples"], 8266)
        self.assertEqual(result["symbol_sources"]["unresolved"], 4573)
        self.assertTrue(result["self_by_function"])
        self.assertTrue(result["inclusive_by_function"])
        self.assertEqual(result, adapters.Load(kArguments.profile))
        self.Write("real-profile-adapted.json", result)

    def test_real_frozen_image_capture(self):
        result = adapters.Load(kArguments.capture)
        self.assertEqual([row["engine_frame"] for row in result["frames"]], [5273, 5274, 5275])
        self.assertTrue(all(row["available"] for row in result["frames"]))
        self.assertEqual(result["capabilities"]["frame_events"]["availability"], "unavailable")
        self.Write("real-capture-adapted.json", result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", required=True)
    parser.add_argument("--profile", required=True)
    parser.add_argument("--capture", required=True)
    kArguments = parser.parse_args()
    Path(kArguments.output).mkdir(parents=True, exist_ok=False)
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(AdapterTests)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    (Path(kArguments.output) / "validation.json").write_text(json.dumps(dict(status="PASS" if result.wasSuccessful() else "FAIL",
        tests=result.testsRun, failures=len(result.failures), errors=len(result.errors), artificial_fixtures="API edge cases only",
        real_profile=kArguments.profile, real_capture=kArguments.capture), indent=2), encoding="utf-8")
    sys.exit(0 if result.wasSuccessful() else 1)

