# AiluEngine Memory Diagnostics

Standalone Windows memory diagnostics CLI (`memory_diag.py`, Python standard library) plus optional bounded read-only Engine/Editor telemetry (`memory.stats`, `memory.status`, `memory.snapshot`, `memory.inventory`).

For cold-agent triage steps, see [docs/agent-playbook.md](docs/agent-playbook.md). For reconciliation, comparability, and rule definitions, see [docs/analysis_rules.md](docs/analysis_rules.md). For validation status and support matrix, see [VALIDATION.md](VALIDATION.md).

## 1. Environment Check & Target Identity

Always start by checking available host tools and verifying target process identity (`pid`, `creation_time_utc`, `exe_path`, `exe_sha256`):

```powershell
$cli = 'Tools/MemoryDiagnostics/memory_diag.py'
python -B $cli doctor --json
python -B $cli status --pid <PID> --json
```

If attaching to a running `Editor.exe` with Editor Automation enabled, pass `--session-file <project>\.ailu\editor_session.json` or `--pipe-name <pipe>` (or set `AILU_AUTOMATION_SESSION`). If the pipe is absent or disconnected, the CLI falls back cleanly to OS-only telemetry.

## 2. Normal Capture (L0 / L1 — Default, Low Overhead)

```powershell
# L0: Windows process counters (Working Set, Private Commit, Peak WS) + optional Engine stats
python -B $cli capture --pid <PID> --level 0 --interval-ms 250 --duration-sec 2 --out 'F:\AiluEngine\TestArtifacts\MemoryDiagnostics\<run_id>'

# L1: L0 + VMMap CSV region breakdown + optional snapshot-consistent Engine GPU inventory
python -B $cli capture --pid <PID> --level 1 --vmmap '<path-to-vmmap64.exe>' --label scene_loaded --out 'F:\AiluEngine\TestArtifacts\MemoryDiagnostics\<run_id>'
```

- VMMap discovery checks `--vmmap`, `MEMORYDIAG_VMMAP`, then `PATH`. First-time Sysinternals EULA acceptance must be done by the user.
- Live captures verify process `pid`, `creation_time_utc`, and `exe_path` both before and after collection to reject PID reuse.

## 3. Deep Capture (L2 / L3 — Explicit Authorization Required)

L2 and L3 modes perturb target timing, enable user-mode stack trace databases, freeze threads (when `--freeze --authorize-freeze` is passed), or attach `cdb.exe`. **Run them only after explicit user consent and always archive them in separate run directories from L0/L1 baselines.**

```powershell
# L2 Heap (isolated launch with PEB NtGlobalFlag |= 0x1000 UST, no global registry edits)
python -B $cli run --exe '<target.exe>' --level 2 --target heap --timeout 120 --out '<new-run-dir>'

# L2 Heap with non-invasive CDB minidump bracketed by before/after UMDH (freezes threads briefly)
python -B $cli run --exe '<target.exe>' --level 2 --target heap --freeze --authorize-freeze --timeout 120 --out '<new-run-dir>'

# L3 Read-only VirtualQueryEx + QueryWorkingSetEx snapshot (no debugger, snapshot_only depth)
python -B $cli capture --pid <PID> --level 3 --target virtual-memory --out '<new-run-dir>'

# L3 Isolated CDB allocation/WDDM trace (VirtualAlloc / WriteCombine / Private RW)
python -B $cli run --exe '<target.exe>' --level 3 --target virtual-memory --timeout 120 --out '<new-run-dir>'
python -B $cli run --case '<case_id>' --level 3 --target writecombine --out '<new-run-dir>'
```

- `--case` reads from `Test/E2eBenchmarkCases.json` by default (override with `--cases-file`, `--project`, `--scene`, `--target-arg`).
- `--etw` is opt-in, uses an isolated session name, and never elevates privileges or disturbs existing ETW sessions.
- Attaching L2 to a running process without UST (`capture --pid <PID> --level 2`) exits `3` unless `--freeze --authorize-freeze` is explicitly supplied (`partial` accounting with `missing_stack` preserved in the denominator).

## 4. Offline Import & Recompute (Cross-Machine Portable)

If archived `F:\...` paths do not exist on your machine, pass your local archive or fixture path directly to `--input`, `--evidence-root`, `--pdb-root`, and `--llvm-bin`:

```powershell
# Import VMMap CSV, UMDH txt, frozen heap directory, or WDDM/Private-RW artifacts
python -B $cli import --input '<your-vmmap-heap-or-wddm-path>' --out '<new-run-dir>'

# Import with explicit local symbol directories and offline PDB validation
python -B $cli import --input '<your-heap-dir>' --symbol-images '<your-bin-dir>' --symbol-path '<your-pdb-dir>' --out '<new-run-dir>'

# Historical M0 archive replay (pass your own local paths)
python -B Tools/MemoryDiagnostics/bootstrap/evidence_index.py --evidence-root '<your-evidence-root>' --out '<out-dir>' --pdb-root '<your-pdb-root>' --llvm-bin '<your-llvm-bin>'
python -B Tools/MemoryDiagnostics/bootstrap/historical_replay.py --evidence-root '<your-evidence-root>' --out '<out-dir>'
```

Symbolization validates exact PDB CodeView `GUID + age` via `llvm-pdbutil.exe`, rejects mismatched PDBs, falls back to matching PE exports when PDBs are absent, and defaults to `--offline` (pass `--no-offline` only if external symbol servers are intentionally configured).

## 5. Analysis Commands (Offline, Zero Live Process Access)

```powershell
# Six-section summary + diagnostic rule recommendations (or multi-run non-additive overview with --runs)
python -B $cli report --run '<run-dir>' --top 20
python -B $cli report --runs '<runA>' '<runB>' --top 20

# Same-sample exact ledger check (process | heap | virtual_memory | engine | all)
python -B $cli reconcile --run '<run-dir>' --domain process --json

# Comparability-gated diff between two runs/snapshots
python -B $cli diff --before '<runA>' --after '<runB>' --group callsite --top 20
python -B $cli diff --before '<runA>:<snap>' --after '<runB>:<snap>' --mode config_ab --allow-change pix --json

# Multi-point trend classification (linear_growth | warmup_plateau | release_lag | noise_oscillation | stable)
python -B $cli growth --run '<cycles-dir>' --metric os_process.process.private_commit --phase unloaded --json

# Top consumers in heap or virtual_memory domain
python -B $cli top --run '<run-dir>' --domain heap --group callsite --limit 30
python -B $cli top --run '<run-dir>' --domain virtual_memory --group engine_owner --limit 30
```

## 6. Editor Automation Methods (Read-Only Telemetry)

When `Editor.exe` is running with the Automation pipe active, `EditorAutomationRegistry` exposes four `read_only` methods (all execute on the Editor main thread safe point without enabling `_track_leaks`, GPU idle, or external debuggers):

| Method | Purpose | Key Arguments |
|---|---|---|
| `memory.stats` / `memory.status` | O(1) process, allocator, DXGI, pools, CPU assets, GPU summary + `freshness`, `scope`, `availability` | `include_gpu` (bool) |
| `memory.snapshot` | Capture bounded read-only DTO (`kMemoryTelemetrySnapshotCacheCapacity=8`, default TTL `120s`) and return `snapshot_id` + `sampling_interval` | `include_gpu` (bool), `ttl_sec` ([1, 600]) |
| `memory.inventory` | Page or filter (`domain`, `owner`, `type`) consistently against `snapshot_id`, or export `.json` inside the controlled artifact directory | `snapshot_id`, `domain` (`all`/`gpu_resource`/`pool`/`cpu_asset`), `owner`, `type`, `max_entries` ([1, 1024] inline / [1, 8192] export), `offset`, `include_retiring`, `output_path` |

- `offset > 0` requires `snapshot_id` (prevents cross-sample pagination drift). Expired snapshots fail with `timeout` (`snapshot_expired`); unknown/evicted snapshots fail with `capture_not_found`.
- `output_path` is restricted to `<ProjectRoot>/Saved/Automation/MemoryDiagnostics` (or `<AppCachePath>/Automation/MemoryDiagnostics`), requires `.json`, rejects `..` traversal, and refuses to overwrite existing files (`path_not_allowed`).

## 7. Benchmark & Validation Commands

```powershell
# Unit & integration suite (CLI + analysis + mock IPC; native tests skip cleanly if binaries/tools are absent)
python -B -m unittest discover -s Tools/MemoryDiagnostics/tests -v

# Engine C++ telemetry smoke & fault-injection fixture
F:\AiluEngine\artifacts\out\test\bin\x64\debug\MemoryTelemetrySmoke.exe --out 'F:\AiluEngine\TestArtifacts\MemoryDiagnostics\Smoke'
F:\AiluEngine\artifacts\out\test\bin\x64\debug\MemoryDiagnosticFixture.exe --scenario all --cycles 6 --out 'F:\AiluEngine\TestArtifacts\MemoryDiagnostics\Fixture'

# Editor Automation CPU-only telemetry contract test
F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe "<path-to-project>\Project.ailuproject" --batch --graphics none --engine-res-root "<repo>\Engine\Res" --run-tests Memory.AutomationTelemetry --report "F:\AiluEngine\TestArtifacts\MemoryDiagnostics\BatchReport.json"

# Memory Benchmark suite (reuses Test/RunBenchmark.py; cases in Test/MemoryBenchmarkCases.json)
python -B Test/RunBenchmark.py --case memory.editor.empty --executable 'F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe' --build-directory 'F:\AiluEngine\build\debug' --output-root 'F:\AiluEngine\TestArtifacts\MemoryDiagnostics\Benchmark'
```

Set `AILU_TEST_BIN_DIR` if your test executables live outside `<repo>/artifacts/out/test/bin/x64/debug` or `F:/AiluEngine/artifacts/out/test/bin/x64/debug`.

## 8. Data Contract, Exit Codes & Failure Recovery

- **Schema v1**: [schema/manifest.v1.json](schema/manifest.v1.json) and [schema/snapshot.v1.json](schema/snapshot.v1.json). Unsigned 64-bit byte and count metrics are stored as decimal strings; missing metrics are `null` with an explicit `reason`.
- **Output layout**: `<out>/manifest.json`, `<out>/invocation.json`, `<out>/validation.json`, `<out>/memory.json`, `<out>/summary.md`, `<out>/raw/`, `<out>/logs/`.
- **Exit codes**:
  - `0`: Usable artifact tree produced (`validation.json` records `success` or `partial`).
  - `2`: Invalid CLI arguments, bad snapshot/run reference, or unsupported/corrupt import input.
  - `3`: Blocked by missing tool (`--vmmap`/`--cdb`/`--umdh`), missing `--authorize-freeze`, missing target UST, or OS permission error.
  - `4`: Live capture/normalization failure or tool timeout.
- **Recovery**: On any failure after run initialization, `manifest.json`, `validation.json`, and `logs/` remain on disk with the exact failure reason; owned child processes (`run`) are terminated only after PID + creation-time verification, and global system/registry/ETW state is left untouched.
