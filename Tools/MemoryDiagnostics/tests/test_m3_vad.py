import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from analysis.virtual_memory import AttributeVirtualMemoryRegions, ParseVadProbeTrace
from capture.vad_capture import (
    FindSyscallRetOffset,
    ProbeEtwSessionCapability,
    ScanVirtualMemory,
    StopEtwSession,
    VadProbePrerequisites,
)
from process_info import DependencyBlocked, ReadProcess

kFixtureSource = Path(__file__).parent / "fixtures/m3/vad_probe_fixture.cpp"
kDx12FixtureSource = Path(__file__).parent / "fixtures/m3/dx12_wddm_probe.cpp"


def _SampleRegions():
    return [
        {
            "address": "0x0000010000000000", "end": "0x0000010000100000",
            "allocation_base": "0x0000010000000000", "size_bytes": str(1024 * 1024),
            "state": "commit", "type": "private", "protection": "Read/Write",
            "is_write_combine": False, "commit_bytes": str(1024 * 1024),
            "private_bytes": str(1024 * 1024), "working_set_bytes": str(512 * 1024),
            "working_set_reason": None, "evidence_id": "vad_scan", "sample_utc": "2026-11-25T07:00:00Z",
        },
        {
            "address": "0x0000010000100000", "end": "0x0000010000300000",
            "allocation_base": "0x0000010000000000", "size_bytes": str(2 * 1024 * 1024),
            "state": "reserve", "type": "private", "protection": "Read/Write",
            "is_write_combine": False, "commit_bytes": "0",
            "private_bytes": "0", "working_set_bytes": "0",
            "working_set_reason": None, "evidence_id": "vad_scan", "sample_utc": "2026-11-25T07:00:00Z",
        },
    ]


class VirtualMemoryAttributionTests(unittest.TestCase):
    def test_negative_guards_cross_pid_lifetime_overlap_missing_stack_loss_and_size_only(self):
        identity = {"pid": 100, "creation_time_utc": "2026-11-25T07:00:00Z"}
        regions = _SampleRegions()
        events = [
            # Wrong PID -> must be rejected!
            {"seq": 1, "tick": 10, "pid": 999, "tid": "1", "api": "CreateAllocation.return", "paired": True,
             "action": "commit", "base": 0x10000000000, "start": 0x10000000000, "end": 0x10000100000,
             "stack": ["Engine_d!WrongPid+0x10"]},
            # Wrong creation time -> must be rejected!
            {"seq": 2, "tick": 11, "pid": 100, "creation_time_utc": "2026-11-25T06:00:00Z", "tid": "1",
             "api": "CreateAllocation.return", "paired": True, "action": "commit",
             "base": 0x10000000000, "start": 0x10000000000, "end": 0x10000100000,
             "stack": ["Engine_d!WrongLifetime+0x10"]},
            # Size-only match at non-overlapping address -> must NOT attribute!
            {"seq": 3, "tick": 12, "pid": 100, "tid": "1", "api": "NtAllocateVirtualMemory.return", "paired": True,
             "action": "commit", "base": 0x20000000000, "start": 0x20000000000, "end": 0x20000100000,
             "stack": ["Engine_d!SizeOnlyDecoy+0x10"]},
            # Old generation allocated then released -> must NOT bleed onto reused generation!
            {"seq": 4, "tick": 13, "pid": 100, "tid": "1", "api": "NtAllocateVirtualMemory.return", "paired": True,
             "action": "commit", "base": 0x10000000000, "start": 0x10000000000, "end": 0x10000100000,
             "stack": ["Engine_d!OldOwner+0x10"]},
            {"seq": 5, "tick": 14, "pid": 100, "tid": "1", "api": "NtFreeVirtualMemory.return", "paired": True,
             "action": "release", "base": 0x10000000000, "start": 0x10000000000, "end": 0x10000100000, "stack": []},
            # New generation: first half has NO stack (must stay unknown, not fabricate callsite),
            # second half has two overlapping candidates -> must stay correlated + ambiguous!
            {"seq": 6, "tick": 15, "pid": 100, "tid": "1", "api": "NtAllocateVirtualMemory.return", "paired": True,
             "action": "commit", "base": 0x10000000000, "start": 0x10000000000, "end": 0x10000080000, "stack": []},
            {"seq": 7, "tick": 16, "pid": 100, "tid": "1", "api": "CreateAllocation.return", "paired": True,
             "action": "commit", "base": 0x10000000000, "start": 0x10000080000, "end": 0x10000100000,
             "stack": ["nvwgf2umx!Alloc+0x10", "Engine_d!CandidateA+0x10"]},
            {"seq": 8, "tick": 17, "pid": 100, "tid": "1", "api": "CreateAllocation.return", "paired": True,
             "action": "commit", "base": 0x10000000000, "start": 0x10000080000, "end": 0x10000100000,
             "ambiguous_overlap": True, "stack": ["nvwgf2umx!Alloc+0x20", "Engine_d!CandidateB+0x10"]},
        ]
        attr = AttributeVirtualMemoryRegions(identity, regions, events, lost_events=2)
        cov = attr["coverage"]
        self.assertEqual(cov["rejected_events"], 2)
        self.assertEqual(cov["lost_events"], 2)
        self.assertEqual(int(cov["committed_bytes"]), 1024 * 1024)
        self.assertEqual(int(cov["reserved_only_bytes"]), 2 * 1024 * 1024)
        self.assertEqual(int(cov["attributed_exact_bytes"]), 0)
        self.assertEqual(int(cov["ambiguous_bytes"]), 512 * 1024)
        self.assertEqual(int(cov["unknown_bytes"]), 512 * 1024)
        owners_text = " ".join(r["engine_owner"] for r in attr["by_engine_owner"])
        self.assertNotIn("WrongPid", owners_text)
        self.assertNotIn("WrongLifetime", owners_text)
        self.assertNotIn("SizeOnlyDecoy", owners_text)
        self.assertNotIn("OldOwner", owners_text)
        # Split committed region subintervals must not fabricate proportional working_set_bytes.
        committed_subs = [s for s in attr["subintervals"] if s["state"] == "commit"]
        self.assertEqual(len(committed_subs), 2)
        self.assertTrue(all(s["working_set_bytes"] is None for s in committed_subs))

    def test_missing_working_set_and_etw_conflict_and_cleanup_recovery(self):
        identity = {"pid": 100, "creation_time_utc": "2026-11-25T07:00:00Z"}
        no_ws_region = [{**_SampleRegions()[0], "working_set_bytes": None, "working_set_reason": "Unavailable"}]
        attr = AttributeVirtualMemoryRegions(identity, no_ws_region, events=())
        self.assertIsNone(attr["coverage"]["working_set_bytes"])
        self.assertIn("working_set_reason", attr["coverage"])

        with mock.patch("capture.vad_capture.ListActiveEtwSessions", return_value=["ExistingUserSession"]):
            with self.assertRaisesRegex(DependencyBlocked, "ExistingUserSession"):
                ProbeEtwSessionCapability("ExistingUserSession", Path("unused.etl"))

        with mock.patch("capture.vad_capture.subprocess.run", return_value=mock.Mock(returncode=5, stderr="Access denied", stdout="")):
            with mock.patch("capture.vad_capture.ListActiveEtwSessions", return_value=["AiluMemDiag_1_abcd"]):
                res = StopEtwSession("AiluMemDiag_1_abcd")
                self.assertFalse(res["stopped"])
                self.assertEqual(res["recovery_cmd"], 'logman stop "AiluMemDiag_1_abcd" -ets')

    def test_syscall_ret_offset_lookup_on_windows_system_dlls(self):
        if os.name != "nt":
            self.skipTest("Windows only")
        sys32 = Path(os.environ.get("SystemRoot", r"C:\Windows")) / "System32"
        self.assertIsNotNone(FindSyscallRetOffset(sys32 / "ntdll.dll", "NtAllocateVirtualMemory"))
        self.assertIsNotNone(FindSyscallRetOffset(sys32 / "win32u.dll", "NtGdiDdDDICreateAllocation"))


class VirtualMemoryLiveFixtureTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir=os.environ.get("MEMORYDIAG_TEST_TMP"))
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def test_live_virtual_alloc_reserve_commit_ws_and_address_reuse(self):
        prereq = VadProbePrerequisites()
        if not prereq["ready"]:
            self.skipTest("CDB / VS BuildTools / Debuggers SDK unavailable")

        build_dir = self.root / "bin"
        build_dir.mkdir()
        exe = build_dir / "vad_probe_fixture.exe"
        pdb = build_dir / "vad_probe_fixture.pdb"
        build_cmd = build_dir / "build.cmd"
        build_cmd.write_text(
            f'@echo off\r\ncall "{prereq["vcvars64"]}"\r\n'
            f'cl /nologo /Zi /Od /EHsc "{kFixtureSource}" /Fe:"{exe}" /Fd:"{pdb}"\r\n',
            encoding="utf-8",
        )
        comp = subprocess.run(["cmd.exe", "/c", str(build_cmd)], cwd=build_dir, capture_output=True, text=True, check=False)
        self.assertEqual(comp.returncode, 0, comp.stdout + comp.stderr)

        ready_file = self.root / "vad.ready"
        run_dir = self.root / "l3_run"
        cli = Path(__file__).resolve().parents[1] / "memory_diag.py"
        res = subprocess.run(
            [
                sys.executable, "-B", str(cli),
                "run", "--exe", str(exe), "--args", str(ready_file),
                "--level", "3", "--target", "virtual-memory",
                "--ready-file", str(ready_file), "--ready-delay-sec", "0.2",
                "--timeout", "60", "--out", str(run_dir),
            ],
            capture_output=True, text=True, check=False,
        )
        self.assertEqual(res.returncode, 0, f"L3 run failed:\nstdout={res.stdout}\nstderr={res.stderr}")
        manifest = json.loads((run_dir / "manifest.json").read_text(encoding="utf-8"))
        self.assertEqual(manifest["status"], "success")
        self.assertTrue(manifest["cleanup"]["target"]["terminated"])
        with self.assertRaises(OSError):
            ReadProcess(manifest["process"]["pid"])

        ready_text = ready_file.read_text(encoding="utf-8")
        tokens = dict(part.split("=", 1) for part in ready_text.strip().split() if "=" in part)
        touched_base = f"0x{int(tokens['touched'], 16):016x}"
        untouched_base = f"0x{int(tokens['untouched'], 16):016x}"
        reused_base = f"0x{int(tokens['reused'], 16):016x}"
        partial_base = f"0x{int(tokens['partial'], 16):016x}"

        regions = json.loads((run_dir / "vad_regions.json").read_text(encoding="utf-8"))
        by_alloc = {}
        for r in regions:
            by_alloc.setdefault(r["allocation_base"], []).append(r)

        # Touched: 1 MiB commit with WS > 0, 3 MiB reserve-only with commit == 0 & WS == 0.
        touched_regs = by_alloc[touched_base]
        self.assertEqual(sum(int(r["commit_bytes"]) for r in touched_regs), 1024 * 1024)
        self.assertGreater(sum(int(r["working_set_bytes"]) for r in touched_regs if r["state"] == "commit"), 0)
        self.assertEqual(sum(int(r["size_bytes"]) for r in touched_regs if r["state"] == "reserve"), 3 * 1024 * 1024)

        # Untouched: 2 MiB commit, 0 WS.
        untouched_regs = by_alloc[untouched_base]
        self.assertEqual(sum(int(r["commit_bytes"]) for r in untouched_regs), 2 * 1024 * 1024)
        self.assertEqual(sum(int(r["working_set_bytes"]) for r in untouched_regs), 0)

        # Partial decommit: 512 KiB commit + 512 KiB reserve-only.
        partial_regs = by_alloc[partial_base]
        self.assertEqual(sum(int(r["commit_bytes"]) for r in partial_regs), 512 * 1024)
        self.assertEqual(sum(int(r["size_bytes"]) for r in partial_regs if r["state"] == "reserve"), 512 * 1024)

        # Reused block attributed to ReuseVirtualAlloc, NOT AllocateOldAndFree!
        reused_owners = " ".join(owner for r in by_alloc[reused_base] for owner in r["engine_owners"])
        self.assertIn("ReuseVirtualAlloc", reused_owners)
        self.assertNotIn("AllocateOldAndFree", reused_owners)

        # Offline top and report work without a live process.
        top_out = subprocess.run(
            [sys.executable, "-B", str(cli), "top", "--run", str(run_dir), "--domain", "virtual_memory", "--group", "engine_owner"],
            capture_output=True, text=True, encoding="utf-8", check=True,
        ).stdout
        self.assertIn("ReserveAndCommitTouched", top_out)
        rep_out = subprocess.run(
            [sys.executable, "-B", str(cli), "report", "--run", str(run_dir)],
            capture_output=True, text=True, encoding="utf-8", check=True,
        ).stdout
        self.assertIn("Virtual memory / VAD / WDDM attribution", rep_out)

    def test_snapshot_only_capture_on_live_process(self):
        if os.name != "nt":
            self.skipTest("Windows only")
        cli = Path(__file__).resolve().parents[1] / "memory_diag.py"
        out = self.root / "snap_only"
        proc = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(15)"])
        self.addCleanup(lambda: (proc.kill(), proc.wait()) if proc.poll() is None else None)
        res = subprocess.run(
            [sys.executable, "-B", str(cli), "capture", "--pid", str(proc.pid), "--level", "3", "--target", "virtual-memory", "--out", str(out)],
            capture_output=True, text=True, check=False,
        )
        self.assertEqual(res.returncode, 0, res.stderr)
        val = json.loads((out / "validation.json").read_text(encoding="utf-8"))
        self.assertEqual(val["status"], "partial")
        cov = json.loads((out / "vad_coverage.json").read_text(encoding="utf-8"))
        self.assertEqual(cov["replay_depth"], "snapshot_only")

    def test_real_dx12_wddm_allocation_and_driver_origin_attribution(self):
        prereq = VadProbePrerequisites()
        if not prereq["ready"]:
            self.skipTest("CDB / VS BuildTools / Debuggers SDK unavailable")
        build_dir = self.root / "dx12_bin"
        build_dir.mkdir()
        exe = build_dir / "dx12_wddm_probe.exe"
        pdb = build_dir / "dx12_wddm_probe.pdb"
        build_cmd = build_dir / "build.cmd"
        build_cmd.write_text(
            f'@echo off\r\ncall "{prereq["vcvars64"]}"\r\n'
            f'cl /nologo /Zi /Od /EHsc "{kDx12FixtureSource}" /Fe:"{exe}" /Fd:"{pdb}" /link d3d12.lib dxgi.lib\r\n',
            encoding="utf-8",
        )
        comp = subprocess.run(["cmd.exe", "/c", str(build_cmd)], cwd=build_dir, capture_output=True, text=True, check=False)
        self.assertEqual(comp.returncode, 0, comp.stdout + comp.stderr)

        ready_file = self.root / "dx12.ready"
        run_dir = self.root / "dx12_run"
        cli = Path(__file__).resolve().parents[1] / "memory_diag.py"
        res = subprocess.run(
            [
                sys.executable, "-B", str(cli),
                "run", "--exe", str(exe), "--args", str(ready_file),
                "--level", "3", "--target", "virtual-memory",
                "--ready-file", str(ready_file), "--ready-delay-sec", "0.2",
                "--timeout", "60", "--out", str(run_dir),
            ],
            capture_output=True, text=True, check=False,
        )
        self.assertEqual(res.returncode, 0, f"DX12 L3 run failed:\nstdout={res.stdout}\nstderr={res.stderr}")
        ready_text = ready_file.read_text(encoding="utf-8")
        tokens = dict(part.split("=", 1) for part in ready_text.strip().split() if "=" in part)
        mapped_addr = int(tokens["mapped"], 16)
        self.assertGreater(mapped_addr, 0)

        regions = json.loads((run_dir / "vad_regions.json").read_text(encoding="utf-8"))
        mapped_region = next(
            (r for r in regions if int(r["address"], 16) <= mapped_addr < int(r["end"], 16)),
            None,
        )
        self.assertIsNotNone(mapped_region, f"Mapped D3D12 address 0x{mapped_addr:x} absent from vad_regions.json")
        self.assertGreater(int(mapped_region["commit_bytes"]), 0)
        # Verify WDDM / driver / API origin was captured on the mapped region or process WDDM events.
        origins = json.loads((run_dir / "vad_origins.json").read_text(encoding="utf-8"))
        apis = " ".join(r["api_caller"] for r in origins["by_api_caller"])
        drivers = " ".join(r["driver_origin"] for r in origins["by_driver_origin"])
        self.assertTrue("CreateAllocation" in apis or "Lock2" in apis or "NtAllocateVirtualMemory" in apis, apis)
        self.assertTrue(any(d in drivers for d in ("win32u", "d3d12core", "nvwgf2umx", "d3d12")), drivers)
        owners_text = " ".join(r["engine_owner"] for r in origins["by_engine_owner"])
        self.assertTrue("CreateUploadBufferAndMap" in owners_text or "CreateDefaultTexture" in owners_text, owners_text)


if __name__ == "__main__":
    unittest.main()
