import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from analysis.heap_accounting import BuildUmdhRecords, ParseFrozenWalk, ParseUmdh
from analysis.heap_attribution import AttributeAllocations, LoadRules
from analysis.symbols import CanonicalizeName, FindMatchingPdb, LocateLlvmTool, ReadPeInfo
from capture.heap_capture import LaunchWithUst, LocateCdb, LocateUmdh, RunFrozenDump
from memory_diag import ExecuteRun, Report, TopCommand
from process_info import DependencyBlocked, ReadProcess

kProbeSource = Path(__file__).parent / "fixtures/m2/heap_probe.cpp"


def _FindVcvars64():
    for root in (
        Path(r"C:\Program Files (x86)\Microsoft Visual Studio"),
        Path(r"C:\Program Files\Microsoft Visual Studio"),
    ):
        if root.is_dir():
            for path in sorted(root.glob("**/VC/Auxiliary/Build/vcvars64.bat"), reverse=True):
                return path
    return None


def _WriteSyntheticUmdh(path, pid=4242, include_stacks=True):
    lines = [
        f"// UMDH: Logtime 2026-11-25 15:00 - Machine=TEST - PID={pid}",
        "// Loaded modules and symbol info:",
        "//    Base Size ModuleName*ModuleTimeStamp*PdbName*PdbId*PdbAge",
        r"//        7FF700000000   100000 C:\app\Game.exe*11111111*C:\app\Game.pdb*aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa*1",
        r"//        7FFC10000000   100000 C:\Windows\SYSTEM32\d3d12.dll*22222222*d3d12.pdb*bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb*1",
        r"//        7FFC20000000   100000 C:\Windows\SYSTEM32\ntdll.dll*33333333*ntdll.pdb*cccccccccccccccccccccccccccccccc*1",
        "// Start of data for heap @ 0000010000000000",
    ]
    if include_stacks:
        lines.extend([
            "1000 bytes + 10 at 0000010000010000 by BackTrace00001",
            "    00007FFC20001010",
            "    00007FFC10002020",
            "    00007FF700003030",
            "2000 bytes + 20 at 0000010000020000 by BackTrace00002",
            "    00007FF700004040",
            "    00007FF700004040",
            "    00007FF700005050",
            "    00007FF700005050",
            "800 bytes + 0 at 0000010000030000 by BackTrace00003",
            "    0000000000ABCDEF",
        ])
    else:
        lines.append("1000 bytes + 10 at 0000010000010000 by BackTrace00000")
    lines.extend([
        "// End of data for heap @ 0000010000000000",
        "// Start of data for heap @ 0000020000000000",
    ])
    if include_stacks:
        lines.extend([
            "400 bytes + 10 at 0000020000010000 by BackTrace00002",
        ])
    lines.append("// End of data for heap @ 0000020000000000")
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


class HeapAccountingAndRulesTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir=os.environ.get("MEMORYDIAG_TEST_TMP"))
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def test_frozen_walk_accounting_excludes_uncommitted_and_flags_negative_residual(self):
        walk = self.root / "walk.txt"
        walk.write_text(
            "\n".join([
                "0000010000000000 00000002     128      64     64      16    1    0    1    0   ",
                "    Segment at 0000010000000000 to 0000010000010000 (00010000 bytes committed)",
                "      0000010000001000: 01000 . 00400 [01] - busy (003f0)",
                "      0000010000001400: 00000 . 04000 [00] - free",
                "      0000010000010000: 00010000 uncommitted bytes.",
                "    0000010000002000: 00040 - busy (00030)",
                "    0000010000002040: 00040 - free",
                "    0000010000020000: 00020000 [commited 00020000, unused 00000000] - busy",
                "quit:",
            ]),
            encoding="utf-8",
        )
        res = ParseFrozenWalk(walk)
        t = res["totals"]
        self.assertEqual(t["commit"], 64 * 1024 + 0x20000)
        self.assertEqual(t["requested_total"], 0x3f0 + 0x30 + 0x20000)
        self.assertEqual(t["free_slot_total"], 0x4000 + 0x40)
        self.assertEqual(t["uncommitted_range_lines"], 1)
        self.assertEqual(t["residual_bytes"], 0)
        self.assertEqual(
            t["commit"],
            t["requested_total"] + t["free_slot_total"] + t["accounting_overhead_total"] + t["residual_bytes"],
        )

        # Negative residual & duplicate address must be preserved as anomalies, never clamped to 0.
        bad_walk = self.root / "bad_walk.txt"
        bad_walk.write_text(
            "\n".join([
                "0000010000000000 00000002     128       4      4       0    1    0    0    0   ",
                "    Segment at 0000010000000000 to 0000010000001000 (00001000 bytes committed)",
                "      0000010000001000: 02000 . 02000 [01] - busy (01ff0)",
                "      0000010000001000: 02000 . 02000 [01] - busy (01ff0)",
                "quit:",
            ]),
            encoding="utf-8",
        )
        bad = ParseFrozenWalk(bad_walk)
        self.assertLess(bad["totals"]["residual_bytes"], 0)
        self.assertIn("negative_residual", bad["anomalies"])
        self.assertTrue(any(a.startswith("duplicate_block_address") for a in bad["anomalies"]))

        # Incomplete walk rejected.
        trunc = self.root / "trunc.txt"
        trunc.write_text("0000010000000000 00000002 128 64 64 16 1 0 0 0\n", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "Incomplete CDB"):
            ParseFrozenWalk(trunc)

    def test_attribution_driver_ownership_recursive_dedup_and_denominator(self):
        umdh_path = self.root / "sample.umdh.txt"
        _WriteSyntheticUmdh(umdh_path, pid=4242, include_stacks=True)
        parsed = ParseUmdh(umdh_path)
        records, heaps = BuildUmdhRecords(parsed)
        self.assertEqual(len(heaps), 2)
        # Add an explicit missing-stack record to ensure it remains in the denominator.
        records.append({
            "heap_id": 1, "heap_base": "0x10000000000", "address": "0x0000010000090000",
            "generation": 0, "requested_bytes": 512, "actual_bytes": 512, "overhead_bytes": 0,
            "block_kind": "umdh", "stack_pcs": (), "stack_source": "missing_stack", "evidence_id": "umdh_txt",
        })
        attr = AttributeAllocations(
            run_id="r1", snapshot_id="s001", records=records, modules=parsed["modules"],
            cache_dir=self.root / "symcache", rules=LoadRules(), offline=True,
        )
        cov = attr["coverage"]
        expected_total = 0x1000 + 0x2000 + 0x800 + 0x400 + 512
        self.assertEqual(int(cov["denominator_live_bytes"]), expected_total)
        self.assertEqual(int(cov["bytes"]["missing_stack"]), 512)
        self.assertEqual(int(cov["bytes"]["unmapped"]), 0x800)

        excl_mods = {r["module"]: int(r["requested_bytes"]) for r in attr["heap_top"]["exclusive"]["module"]}
        # d3d12.dll stays owned by d3d12.dll rather than being charged to Game.exe!
        self.assertEqual(excl_mods["d3d12.dll"], 0x1000)
        self.assertEqual(excl_mods["game.exe"], 0x2000 + 0x400)
        self.assertEqual(excl_mods["(missing stack)"], 512)
        self.assertEqual(excl_mods["(unmapped)"], 0x800)
        self.assertEqual(sum(excl_mods.values()), expected_total)

        # Inclusive deduplication: BackTrace00002 repeats 0x7FF700004040 and 0x7FF700005050 twice,
        # and appears across 2 blocks (0x2000 and 0x400) -> inclusive count is 2 blocks, NOT 4!
        self.assertFalse(attr["heap_top"]["inclusive"]["additive"])
        inc_calls = {r["callsite_key"]: r for r in attr["heap_top"]["inclusive"]["callsite"]}
        self.assertEqual(int(inc_calls["game.exe!0x403f"]["inclusive_live_blocks"]), 2)
        self.assertEqual(int(inc_calls["game.exe!0x403f"]["inclusive_requested_bytes"]), 0x2000 + 0x400)

    def test_pdb_mismatch_rejected_and_canonicalize_separates_display_name(self):
        llvm_pdbutil = LocateLlvmTool("llvm-pdbutil.exe")
        if llvm_pdbutil is None:
            self.skipTest("llvm-pdbutil.exe unavailable")
        sample_pdb = Path(r"F:\AiluEngine\TestArtifacts\Editor_HeapStacks_20261125_01\symbol-images\d3d12.pdb")
        if not sample_pdb.is_file():
            self.skipTest("Sample PDB missing")
        # d3d12.pdb in symbol-images has Age 3; ask for Age 1 -> MUST be rejected!
        module = {
            "name": "d3d12.dll",
            "path": str(sample_pdb.with_suffix(".dll")),
            "pdb_name": "d3d12.pdb",
            "pdb_guid": "33559936cfbfdf1ec218f82a55778851",
            "pdb_age": 1,
        }
        found, reason = FindMatchingPdb(module, llvm_pdbutil, extra_dirs=[sample_pdb.parent])
        self.assertIsNone(found)
        self.assertIn("pdb_mismatch", reason)
        self.assertNotEqual(
            CanonicalizeName("void __cdecl Foo<int, double, struct VeryLongTemplateArgumentNameForDisplay>::Bar(int)"),
            "",
        )

    def test_import_umdh_missing_ust_and_pid_mismatch_and_freeze_auth(self):
        umdh_no_ust = self.root / "no_ust.umdh.txt"
        _WriteSyntheticUmdh(umdh_no_ust, pid=4242, include_stacks=False)

        # PID mismatch in manifest -> exit 2
        bad_manifest = self.root / "bad_manifest.json"
        bad_manifest.write_text(json.dumps({"process": {"pid": 9999}, "collection": {}}), encoding="utf-8")
        out_bad = self.root / "out_bad"
        rc_bad = self._RunCli(["import", "--input", str(umdh_no_ust), "--manifest", str(bad_manifest), "--out", str(out_bad)])
        self.assertEqual(rc_bad, 2)

        # Missing UST -> partial status, top & report still work offline
        out_no_ust = self.root / "out_no_ust"
        rc_ok = self._RunCli(["import", "--input", str(umdh_no_ust), "--out", str(out_no_ust)])
        self.assertEqual(rc_ok, 0)
        val = json.loads((out_no_ust / "validation.json").read_text(encoding="utf-8"))
        self.assertEqual(val["status"], "partial")
        cov = json.loads((out_no_ust / "coverage.json").read_text(encoding="utf-8"))
        self.assertEqual(cov["stack_coverage_pct"], 0.0)
        self.assertEqual(int(cov["bytes"]["missing_stack"]), 0x1000)

        # Freeze without --authorize-freeze -> blocked (exit 3)
        out_block = self.root / "out_block"
        rc_block = self._RunCli(["capture", "--pid", str(os.getpid()), "--level", "2", "--target", "heap", "--freeze", "--out", str(out_block)])
        self.assertEqual(rc_block, 3)

    def test_freeze_timeout_kills_debugger_and_owned_launch_cleans_up(self):
        fake_proc = mock.Mock()
        fake_proc.communicate.side_effect = [subprocess.TimeoutExpired("cdb", 1), ("", "")]
        fake_proc.poll.return_value = 1
        identity = {"pid": os.getpid(), "creation_time_utc": ReadProcess(os.getpid())["creation_time_utc"],
                    "exe_path": ReadProcess(os.getpid())["exe_path"]}
        with mock.patch("capture.heap_capture.subprocess.Popen", return_value=fake_proc):
            with mock.patch("capture.heap_capture.Path.is_file", return_value=True):
                with self.assertRaises(TimeoutError):
                    RunFrozenDump(Path("cdb.exe"), os.getpid(), identity, self.root / "d.dmp", self.root / "d.log",
                                  timeout=0.1, authorize_freeze=True)
        fake_proc.kill.assert_called_once()
        # Verify LaunchWithUst kills owned child on ready-file timeout.
        cdb = LocateCdb()
        if cdb is not None:
            missing_ready = self.root / "never_created.ready"
            with self.assertRaises(TimeoutError):
                LaunchWithUst(cdb, [sys.executable, "-c", "import time; time.sleep(30)"],
                              self.root / "launch.log", timeout=1.5, ready_file=missing_ready)

    def _RunCli(self, argv):
        return subprocess.run(
            [sys.executable, "-B", str(Path(__file__).resolve().parents[1] / "memory_diag.py"), *argv],
            capture_output=True, text=True, check=False,
        ).returncode


class NativeHeapProbeLiveTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir=os.environ.get("MEMORYDIAG_TEST_TMP"))
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def test_live_probe_ust_frozen_pdb_attribution_and_offline_replay(self):
        vcvars = _FindVcvars64()
        cdb = LocateCdb()
        umdh = LocateUmdh()
        llvm_sym = LocateLlvmTool("llvm-symbolizer.exe")
        llvm_pdb = LocateLlvmTool("llvm-pdbutil.exe")
        if not all((vcvars, cdb, umdh, llvm_sym, llvm_pdb)):
            self.skipTest("MSVC build tools, CDB, UMDH, or LLVM symbol tools unavailable")

        build_dir = self.root / "probe_bin"
        build_dir.mkdir()
        exe_path = build_dir / "heap_probe.exe"
        pdb_path = build_dir / "heap_probe.pdb"
        build_script = build_dir / "build.cmd"
        build_script.write_text(
            f'@echo off\r\ncall "{vcvars}"\r\ncl /nologo /Zi /Od /EHsc "{kProbeSource}" /Fe:"{exe_path}" /Fd:"{pdb_path}"\r\n',
            encoding="utf-8",
        )
        comp = subprocess.run(["cmd.exe", "/c", str(build_script)], cwd=build_dir, capture_output=True, text=True, check=False)
        self.assertEqual(comp.returncode, 0, f"cl failed: {comp.stdout}\n{comp.stderr}")
        pe_info = ReadPeInfo(exe_path)
        self.assertIsNotNone(pe_info["pdb_guid"])

        ready_file = self.root / "probe.ready"
        run_dir = self.root / "live_run"
        res = subprocess.run(
            [
                sys.executable, "-B", str(Path(__file__).resolve().parents[1] / "memory_diag.py"),
                "run", "--exe", str(exe_path), "--args", str(ready_file),
                "--level", "2", "--target", "heap", "--freeze", "--authorize-freeze",
                "--ready-file", str(ready_file), "--timeout", "60", "--out", str(run_dir),
            ],
            capture_output=True, text=True, check=False,
        )
        self.assertEqual(res.returncode, 0, f"run failed:\nstdout={res.stdout}\nstderr={res.stderr}")
        manifest = json.loads((run_dir / "manifest.json").read_text(encoding="utf-8"))
        self.assertEqual(manifest["status"], "success")
        self.assertTrue(manifest["cleanup"]["terminated"])
        # Confirm owned process no longer exists.
        with self.assertRaises(OSError):
            ReadProcess(manifest["process"]["pid"])

        accounting = json.loads((run_dir / "heap_accounting.json").read_text(encoding="utf-8"))
        # Primary heap + secondary HeapCreate heap
        self.assertGreaterEqual(len(accounting["heaps"]), 2)
        for hval in accounting["heaps"].values():
            commit = int(hval["heap_backing_commit_bytes"])
            live = int(hval["live_block_bytes"])
            free = int(hval["free_committed_bytes"])
            ovh = int(hval["accounting_overhead_bytes"])
            residual = int(hval["residual_bytes"])
            self.assertEqual(commit, live + free + ovh + residual)

        heap_top = json.loads((run_dir / "heap_top.json").read_text(encoding="utf-8"))
        excl_calls = {r["callsite"]: int(r["requested_bytes"]) for r in heap_top["exclusive"]["callsite"]}
        all_call_text = "\n".join(excl_calls)
        self.assertIn("AllocateRetainedVirtual64M", all_call_text)
        self.assertIn("heap_probe.cpp", all_call_text)
        self.assertIn("AllocateRetainedMedium", all_call_text)
        self.assertIn("AllocateRetainedLfh", all_call_text)
        self.assertIn("AllocateAndRealloc", all_call_text)
        self.assertIn("ReuseNewOwner", all_call_text)
        self.assertIn("AllocateSecondaryHeap", all_call_text)
        # Freed & overwritten callsites must be absent!
        self.assertNotIn("AllocateAndFreeTemp", all_call_text)
        self.assertNotIn("ReuseOldOwner", all_call_text)
        # Check exact sizes for 64 MiB virtual & realloc & secondary heap
        self.assertEqual(next(v for k, v in excl_calls.items() if "AllocateRetainedVirtual64M" in k), 64 * 1024 * 1024)
        self.assertEqual(next(v for k, v in excl_calls.items() if "AllocateAndRealloc" in k), 0x8800)
        self.assertEqual(next(v for k, v in excl_calls.items() if "ReuseNewOwner" in k), 0x12000)
        self.assertEqual(next(v for k, v in excl_calls.items() if "AllocateSecondaryHeap" in k), 0x55555)

        # Recursive function inclusive deduplication: 0x30000 allocated once across depth 4 -> inclusive_live_blocks == 1!
        inc_calls = {r["callsite"]: int(r["inclusive_live_blocks"]) for r in heap_top["inclusive"]["callsite"]}
        rec_entry = next((blk for k, blk in inc_calls.items() if "RecursiveAlloc" in k), None)
        self.assertEqual(rec_entry, 1)

        # Offline top and report commands work with no live process.
        top_out = subprocess.run(
            [sys.executable, "-B", str(Path(__file__).resolve().parents[1] / "memory_diag.py"),
             "top", "--run", str(run_dir), "--domain", "heap", "--group", "callsite", "--limit", "20"],
            capture_output=True, text=True, encoding="utf-8", check=True,
        ).stdout
        self.assertIn("AllocateRetainedVirtual64M", top_out)
        rep_out = subprocess.run(
            [sys.executable, "-B", str(Path(__file__).resolve().parents[1] / "memory_diag.py"),
             "report", "--run", str(run_dir)],
            capture_output=True, text=True, encoding="utf-8", check=True,
        ).stdout
        self.assertIn("Heap accounting & attribution", rep_out)


if __name__ == "__main__":
    unittest.main()
