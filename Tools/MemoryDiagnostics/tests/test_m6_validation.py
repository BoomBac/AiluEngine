import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

kToolRoot = Path(__file__).resolve().parents[1]
if str(kToolRoot) not in sys.path:
    sys.path.insert(0, str(kToolRoot))

from analysis.baseline_store import CreateBaselineRecord, EvaluateRegression, LoadLatestBaseline, SaveBaseline
from analysis.compare import DiffRuns
from analysis.growth import AnalyzeGrowth
from analysis.rules import EvaluateDiffRules, EvaluateGrowthRules
from analysis.run_loader import LoadRunBundle
from analysis.symbols import FindMatchingPdb, LocateLlvmTool, ReadPeInfo, SymbolResolver
from analysis.virtual_memory import AttributeVirtualMemoryRegions
from capture.heap_capture import LocateCdb, LocateUmdh

kRepoRoot = kToolRoot.parents[1]
kCli = kToolRoot / "memory_diag.py"
_env_bin = os.environ.get("AILU_TEST_BIN_DIR")
_test_bin_dir = next(
    (
        p
        for p in (
            *( [Path(_env_bin)] if _env_bin else [] ),
            kRepoRoot / "artifacts/out/test/bin/x64/debug",
            Path(r"F:\AiluEngine\artifacts\out\test\bin\x64\debug"),
        )
        if (p / "MemoryDiagnosticFixture.exe").is_file()
    ),
    Path(r"F:\AiluEngine\artifacts\out\test\bin\x64\debug"),
)
kFixtureExe = _test_bin_dir / "MemoryDiagnosticFixture.exe"
kMiB = 1024 ** 2


class M6FaultInjectionTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir=os.environ.get("MEMORYDIAG_TEST_TMP"))
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def _RequireFixtureExe(self):
        if not kFixtureExe.is_file():
            self.skipTest(f"Native fixture not built at {kFixtureExe}")

    def test_f01_heap_retain_and_free_l2_attribution(self):
        self._RequireFixtureExe()
        if not (LocateCdb() and LocateUmdh()):
            self.skipTest("cdb.exe or umdh.exe unavailable")
        ready = self.root / "f01.ready"
        run_dir = self.root / "f01_l2"
        res = subprocess.run(
            [
                sys.executable, "-B", str(kCli), "run",
                "--exe", str(kFixtureExe),
                "--args", "f01", str(ready), "30000",
                "--level", "2", "--target", "heap", "--freeze", "--authorize-freeze",
                "--ready-file", str(ready), "--timeout", "90", "--out", str(run_dir),
            ],
            capture_output=True, text=True, encoding="utf-8", check=False,
        )
        self.assertEqual(res.returncode, 0, f"F01 L2 failed:\n{res.stdout}\n{res.stderr}")
        heap_top = json.loads((run_dir / "heap_top.json").read_text(encoding="utf-8"))
        callsites = {r["callsite"]: int(r["requested_bytes"]) for r in heap_top["exclusive"]["callsite"]}
        joined = "\n".join(callsites)
        self.assertIn("F01RetainHeap64M", joined)
        self.assertNotIn("F01TempFree8M", joined)
        retained = next(v for k, v in callsites.items() if "F01RetainHeap64M" in k)
        self.assertEqual(retained, 64 * kMiB)

    def test_f02_f04_f05_f06_f07_native_scenarios_and_oracles(self):
        self._RequireFixtureExe()
        work = self.root / "native_suite"
        proc = subprocess.run(
            [str(kFixtureExe), "--scenario", "all", "--cycles", "6", "--out", str(work)],
            capture_output=True, text=True, encoding="utf-8", check=False,
        )
        self.assertEqual(proc.returncode, 0, f"MemoryDiagnosticFixture failed:\n{proc.stdout}\n{proc.stderr}")
        oracle = json.loads((work / "fixture_oracle.json").read_text(encoding="utf-8"))

        # F02 Allocator tag + exact 32 MiB delta + clean free
        self.assertTrue(oracle["scenarios"]["f02"]["pass"])
        self.assertEqual(oracle["scenarios"]["f02"]["observed_delta_bytes"], 32 * kMiB)
        self.assertTrue(oracle["scenarios"]["f02"]["found_render_tag"])
        self.assertTrue(oracle["scenarios"]["f02"]["cleaned"])

        # F04 GPU Buffer 4 MiB + Texture 1 MiB inventory & clean release
        self.assertTrue(oracle["scenarios"]["f04"]["pass"])
        self.assertEqual(oracle["scenarios"]["f04"]["observed_buf_bytes"], 4 * kMiB)
        self.assertEqual(oracle["scenarios"]["f04"]["observed_tex_bytes"], 1 * kMiB)
        self.assertTrue(oracle["scenarios"]["f04"]["cleaned"])

        # F05 FrameAllocator high-water pool -> POOL_HIGH_WATER, NOT leak
        self.assertTrue(oracle["scenarios"]["f05"]["pass"])
        f05_diff = DiffRuns(work / "f05_before", work / "f05_after", group="pool")
        f05_rules = EvaluateDiffRules(f05_diff, LoadRunBundle(work / "f05_before"), LoadRunBundle(work / "f05_after"))
        self.assertTrue(any(r["rule_id"] == "POOL_HIGH_WATER" and r["status"] == "triggered" for r in f05_rules))
        self.assertFalse(any(r["rule_id"] == "HEAP_LIVE_GROWTH" and r["status"] == "triggered" for r in f05_rules))

        # F06 Retain per cycle -> linear_growth matching 4 MiB/cycle oracle
        g_f06 = AnalyzeGrowth([work / "f06_cycles"], metric="engine_allocator.fixture.injected_bytes", phase="cycle_end")
        self.assertEqual(g_f06["classification"], "linear_growth")
        self.assertAlmostEqual(g_f06["summary"]["slope_per_step"], float(oracle["scenarios"]["f06"]["expected_slope_bytes_per_cycle"]), delta=1.0)
        # Also verify OS counter growth observed in f06_cycles
        g_f06_os = AnalyzeGrowth([work / "f06_cycles"], metric="os_process.counter_sample.private_commit", phase="cycle_end")
        self.assertEqual(g_f06_os["classification"], "linear_growth")

        # F07 Bounded cache -> warmup_plateau, NOT leak
        g_f07 = AnalyzeGrowth([work / "f07_cycles"], metric="engine_allocator.fixture.injected_bytes", phase="cycle_end")
        self.assertEqual(g_f07["classification"], "warmup_plateau")
        r_f07 = EvaluateGrowthRules(g_f07)
        self.assertEqual(r_f07[0]["status"], "not_triggered")

    def test_f03_virtual_reserve_commit_touched_vs_untouched_l3(self):
        self._RequireFixtureExe()
        if not LocateCdb():
            self.skipTest("cdb.exe unavailable")
        ready = self.root / "f03.ready"
        run_dir = self.root / "f03_l3"
        res = subprocess.run(
            [
                sys.executable, "-B", str(kCli), "run",
                "--exe", str(kFixtureExe),
                "--args", "f03", str(ready), "1500",
                "--level", "3", "--target", "virtual-memory",
                "--ready-file", str(ready), "--timeout", "90", "--out", str(run_dir),
            ],
            capture_output=True, text=True, encoding="utf-8", check=False,
        )
        self.assertEqual(res.returncode, 0, f"F03 L3 failed:\n{res.stdout}\n{res.stderr}")
        cov = json.loads((run_dir / "vad_coverage.json").read_text(encoding="utf-8"))
        origins = json.loads((run_dir / "vad_origins.json").read_text(encoding="utf-8"))
        self.assertGreaterEqual(int(cov["committed_bytes"]), 128 * kMiB)
        self.assertGreaterEqual(int(cov["reserved_only_bytes"]), 64 * kMiB)
        # 64 MiB untouched commit remains non-resident so committed_bytes > working_set_bytes.
        if cov.get("working_set_bytes") is not None:
            self.assertGreater(int(cov["committed_bytes"]), int(cov["working_set_bytes"]))
        owner_names = "\n".join(r["engine_owner"] for r in origins["by_engine_owner"])
        self.assertIn("F03VirtualAllocMixed", owner_names)

    def test_f08_bad_pdb_rejected_and_no_fabricated_lines(self):
        self._RequireFixtureExe()
        pe = ReadPeInfo(kFixtureExe)
        self.assertIsNotNone(pe.get("pdb_guid"))
        bad_dir = self.root / "bad_pdb"
        bad_dir.mkdir()
        fake_exe = bad_dir / "MemoryDiagnosticFixture.exe"
        shutil.copy2(kFixtureExe, fake_exe)
        # Copy a different PDB under the matching name to simulate mismatched GUID/Age.
        other_pdb = _test_bin_dir / "MemoryTelemetrySmoke.pdb"
        if not other_pdb.is_file():
            self.skipTest(f"MemoryTelemetrySmoke.pdb unavailable at {other_pdb} for mismatch test")
        shutil.copy2(other_pdb, bad_dir / "MemoryDiagnosticFixture.pdb")
        llvm_pdbutil = LocateLlvmTool("llvm-pdbutil.exe")
        if not llvm_pdbutil:
            self.skipTest("llvm-pdbutil.exe unavailable")
        module = {
            "name": "memorydiagnosticfixture.exe",
            "pdb_guid": pe["pdb_guid"],
            "pdb_age": pe["pdb_age"],
            "pdb_name": "MemoryDiagnosticFixture.pdb",
            "path": str(fake_exe),
        }
        matched, reason = FindMatchingPdb(module, llvm_pdbutil, extra_dirs=[bad_dir])
        self.assertIsNone(matched)
        self.assertTrue(bool(reason))
        resolver = SymbolResolver(self.root / "sym_cache", extra_dirs=[bad_dir], llvm_pdbutil=llvm_pdbutil)
        resolved = resolver.ResolveModules({"memorydiagnosticfixture.exe": module}, {"memorydiagnosticfixture.exe": [0x1000]})
        entry = resolved[("memorydiagnosticfixture.exe", 0x1000)]
        self.assertEqual(entry.get("file"), "")
        self.assertEqual(entry.get("line"), 0)
        self.assertIn(resolver.module_reports["memorydiagnosticfixture.exe"]["status"], ("pdb_mismatch", "pe_export"))

    def test_f09_baseline_immutability_and_regression_gates(self):
        from tests.test_m5_analysis import _CreateSyntheticRun, _MakeMetric
        b_store = self.root / "baselines"
        r1 = _CreateSyntheticRun(self.root / "b1", run_id="b1", pid=10, git_sha="aaa111", metrics=[_MakeMetric("os_process", "process", "private_commit", 200 * kMiB)])
        r2 = _CreateSyntheticRun(self.root / "b2", run_id="b2", pid=11, git_sha="aaa111", metrics=[_MakeMetric("os_process", "process", "private_commit", 202 * kMiB)])
        rec = CreateBaselineRecord("memory.editor.empty", 1, [LoadRunBundle(r1), LoadRunBundle(r2)])
        b_path = SaveBaseline(b_store, rec)
        self.assertTrue(b_path.is_file())
        with self.assertRaises(FileExistsError):
            SaveBaseline(b_store, rec)

        loaded, _ = LoadLatestBaseline(b_store, "memory.editor.empty", build_configuration="Debug")
        # Stable new build
        r_ok = _CreateSyntheticRun(self.root / "c_ok", run_id="c_ok", pid=12, git_sha="bbb222", metrics=[_MakeMetric("os_process", "process", "private_commit", 205 * kMiB)])
        self.assertEqual(EvaluateRegression(loaded, [LoadRunBundle(r_ok)])["status"], "stable")

        # Regressed new build (+80 MiB exceeds 32 MiB / 10% gate)
        r_reg = _CreateSyntheticRun(self.root / "c_reg", run_id="c_reg", pid=13, git_sha="bbb222", metrics=[_MakeMetric("os_process", "process", "private_commit", 285 * kMiB)])
        self.assertEqual(EvaluateRegression(loaded, [LoadRunBundle(r_reg)])["status"], "regressed")

        # Changed case/configuration -> strictly incomparable
        r_bad = _CreateSyntheticRun(self.root / "c_bad", run_id="c_bad", pid=14, git_sha="bbb222", build_config="Release", case_id="OtherCase", metrics=[_MakeMetric("os_process", "process", "private_commit", 200 * kMiB)])
        self.assertEqual(EvaluateRegression(loaded, [LoadRunBundle(r_bad)])["status"], "incomparable")

    def test_f10_collection_failures_blocked_invalid_and_partial(self):
        # 1. Missing VMMap -> exit 3 (blocked)
        missing_out = self.root / "f10_missing_vmmap"
        proc = subprocess.run(
            [sys.executable, "-B", str(kCli), "capture", "--pid", str(os.getpid()), "--level", "1",
             "--vmmap", str(self.root / "missing_vmmap.exe"), "--out", str(missing_out)],
            capture_output=True, text=True, encoding="utf-8", check=False,
        )
        self.assertEqual(proc.returncode, 3)
        self.assertEqual(json.loads((missing_out / "validation.json").read_text(encoding="utf-8"))["status"], "blocked")

        # 2. Truncated VMMap CSV -> exit 2 (invalid_input)
        trunc_csv = self.root / "truncated.csv"
        trunc_csv.write_text("PID:,42\nType,Size,Committed,Private,Total WS\n", encoding="utf-8")
        trunc_out = self.root / "f10_trunc"
        proc2 = subprocess.run(
            [sys.executable, "-B", str(kCli), "import", "--input", str(trunc_csv), "--out", str(trunc_out)],
            capture_output=True, text=True, encoding="utf-8", check=False,
        )
        self.assertEqual(proc2.returncode, 2)
        self.assertEqual(json.loads((trunc_out / "validation.json").read_text(encoding="utf-8"))["status"], "invalid_input")

        # 3. Trace lost events -> explicitly flagged in coverage & non-zero lost_events
        attr = AttributeVirtualMemoryRegions(
            {"pid": 100, "creation_time_utc": "2026-11-25T00:00:00Z"},
            [{"address": "0x0000010000000000", "end": "0x0000010000010000", "allocation_base": "0x0000010000000000",
              "size_bytes": "65536", "state": "commit", "type": "private", "protection": "Read/Write",
              "is_write_combine": False, "commit_bytes": "65536", "private_bytes": "65536",
              "working_set_bytes": "65536", "working_set_reason": None, "evidence_id": "vad_scan"}],
            events=(), lost_events=5, replay_depth="raw_events",
        )
        self.assertEqual(attr["coverage"]["lost_events"], 5)


if __name__ == "__main__":
    unittest.main()
