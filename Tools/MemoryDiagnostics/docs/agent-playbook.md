# AiluEngine Memory Diagnostics — Agent Playbook

This short playbook lets a cold Agent diagnose process, heap, virtual memory, and GPU memory issues without prior conversation context or temporary scripts.

## Golden Rules

1. **Read-only by default**: Start with `doctor --json` and L0/L1. Never jump straight to L2/L3, freeze, debugger attach, ETW, or elevation without explicit user authorization.
2. **Never invent or add across samples**: Different runs, frozen vs non-frozen captures, and OS commit vs Working Set vs DXGI usage are distinct statistical domains. Null metrics carry a `reason`; never treat missing values as `0`.
3. **Never auto-modify Engine business modules**: Report evidence, attribution, confidence, limitations, and suggested next commands or follow-up tasks. Do not edit rendering/allocator/scene strategies during diagnosis.
4. **Preserve evidence**: Store all live runs under a dedicated run directory (e.g. `F:\AiluEngine\TestArtifacts\MemoryDiagnostics\<run_id>` or user-specified `--out`), never inside the git checkout.

## 5-Step Workflow

### Step 1: Check Host Capabilities & Target Identity

```powershell
$cli = 'Tools/MemoryDiagnostics/memory_diag.py'
python -B $cli doctor --json
python -B $cli status --pid <PID> --json
```

- Verify `l0`, `l1`, `l2_umdh`, `l2_frozen`, `l3_vad_snapshot`, `l3_cdb_trace`, and `symbolizer_ready`.
- If attaching to a running `Editor.exe`, pass `--session-file <project>\.ailu\editor_session.json` (or `--pipe-name`) to include `memory.stats` / `memory.status` telemetry. If disconnected, CLI gracefully falls back to OS-only telemetry.

### Step 2: Run L0 or L1 Baseline First

```powershell
python -B $cli capture --pid <PID> --level 0 --interval-ms 250 --duration-sec 2 --out <run_dir>
python -B $cli capture --pid <PID> --level 1 --out <run_dir>
python -B $cli report --run <run_dir> --top 20
```

Read `<run_dir>/summary.md` and `memory.json` (never load giant raw CSVs into context unless debugging parser output).

### Step 3: Pick Primary Pressure & Follow Diagnostic Rules

Check `primary_process_metrics` and `findings` in `report --run <run_dir> --json` (or `summary.md`):

| Observed Pattern | Likely Domain | Next Recommended Command |
|---|---|---|
| Heap `Working Set` dominates | `resident_ws` | Authorized L2 (`run --level 2 --target heap`) or `diff --group callsite` |
| `WriteCombine` high commit / low WS | `private_commit` | Authorized L3 (`run --level 3 --target writecombine`) or `capture --level 3` |
| Pool `capacity_bytes` stays high while `used_bytes` drops | `pool_capacity` | `diff --before <A> --after <B> --group pool` (verify `POOL_HIGH_WATER` vs leak) |
| GPU resources grow across cycles without retiring | `gpu_budget` | `diff --before <A> --after <B> --group resource` |
| Reload/idle cycle trend unclear | `private_commit` | `growth --run <cycles_dir> --metric os_process.process.private_commit --phase unloaded` |
| Existing evidence already saved on disk | Offline | `reconcile --run <dir>`, `top --run <dir>`, `diff --before <A> --after <B>` |

### Step 4: Escalate to L2 / L3 Only With Explicit Authorization

- **L2 Heap (isolated launch with UST)**:
  `python -B $cli run --exe <target.exe> --level 2 --target heap --out <run_dir>`
- **L2 Frozen Minidump (freezes threads briefly — requires explicit consent)**:
  `python -B $cli run --exe <target.exe> --level 2 --target heap --freeze --authorize-freeze --out <run_dir>`
- **L3 Read-Only Virtual Memory / WS Snapshot (no debugger)**:
  `python -B $cli capture --pid <PID> --level 3 --target virtual-memory --out <run_dir>`
- **L3 CDB Allocation Origin Trace (isolated launch, explicit consent)**:
  `python -B $cli run --exe <target.exe> --level 3 --target writecombine --out <run_dir>`

Archive L2/L3 runs separately from L0/L1 baselines. `diff` and `reconcile` automatically enforce comparability and reject cross-sample equating.

### Step 5: Report Findings & Next Action

Every final summary must state:
1. Sample identity (`run_id`, `pid`, `creation_time_utc`, `build_config`, `collection.level`).
2. Primary metric (e.g. `working_set` vs `private_commit` vs `dxgi.local_current_usage_bytes`) and top owners/callsites with exact byte counts.
3. Coverage & confidence (`coverage.json` / `vad_coverage.json`, missing stacks/PDBs, `partial` reasons).
4. Recommended next verification command or separate optimization follow-up task.
