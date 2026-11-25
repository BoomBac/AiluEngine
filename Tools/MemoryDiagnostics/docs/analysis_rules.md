# M5 Analysis, Reconciliation, Growth & Diagnostic Rules

## 1. Snapshot Identity & Comparability (`analysis/comparability.py`)

Two distinct concepts are strictly separated:

- **Exact Reconciliation (`reconcile`)**: valid only within a single snapshot (`run_id`, `snapshot_id`, `pid`, `creation_time_utc`, `collection` boundary). Cross-PID, cross-snapshot, frozen-vs-VMMap, and cross-collector totals are never equated or summed.
- **Statistical Comparison (`diff`, `growth`)**: compares snapshots across runs/builds after checking comparability dimensions (`collection.level`, `collection.consistency`, `build_configuration`, `case_id`, `scene_fingerprint`, `resolution`, `git_sha`, `phase`, `config_toggles`, `vad_replay_depth`, and `legacy_identity`).
  - Verdicts: `comparable`, `conditional`, `incomparable`.
  - Modes: `standard`, `build_regression` (expects `git_sha` change), `config_ab` (requires explicit `--allow-change <toggle>` and flags confounding changes).
  - **Coverage Drift Guard**: shifts in `missing_stack` / `unknown_bytes` are surfaced alongside attributed deltas so improved symbol/stack coverage is never misread as physical memory growth.

## 2. Exact Reconciliation Ledgers (`analysis/reconcile.py`)

All ledger arithmetic runs in exact `int` bytes (`0` arbitrary percentage tolerance). Negative residuals trigger explicit `status: "anomaly"`.

| Domain | Denominator | Mutually Exclusive Partition | Non-Additive Observations |
|---|---|---|---|
| `process` | VMMap `Total.commit` / `Total.working_set` | VMMap non-child categories (`heap`, `image`, `mapped_file`, `shareable`, `stack`, `page_table`, `unusable`, `private_data`) | `WriteCombine` + `private_data_other` (subset of `Private Data`); `GetProcessMemoryInfo` counters; VMMap `Private` column quirks |
| `heap` | Frozen `heap_backing_commit_bytes` | `live_block_bytes + free_committed_bytes + accounting_overhead_bytes + residual_bytes` | `adjacent_vmmap_observation` (cross-sample); UMDH-only lacks commit denominator |
| `virtual_memory` | VAD `committed_bytes` | `attributed_exact + attributed_correlated + unknown_bytes` (`working_set + non_resident_commit` separately) | `reserved_only_bytes`, `writecombine_commit_bytes`, `ambiguous_bytes` (subset of correlated), `formerly_unmatched_subset` |
| `engine` | `unique_pool_capacity_bytes` (excluding `shares_backing=true`) | `used_bytes` vs unused/cached | `dxgi.local_current_usage_bytes`, `unique_native_backing_bytes` (deduplicated by `shared_backing_id`), `total_logical_bytes` |

## 3. Diff & Growth (`analysis/compare.py`, `analysis/growth.py`)

- `diff`: aligns metrics by `(domain, scope, metric)` and groups by `category`, `module`, `callsite` (with `NormalizeCallsiteIdentity` for cross-build RVA/line shifts), `owner`, `pool`, or `resource` (semantic cross-process identity + `shared_backing_id` deduplication).
- `growth`: aligns points by `--phase`, requires at least 3 comparable valid points (5–10 cycles recommended), retains all spikes/outliers in regression while flagging them, and classifies into `insufficient_evidence`, `linear_growth`, `warmup_plateau`, `release_lag`, `noise_oscillation`, or `stable`.

## 4. Diagnostic Rules (`analysis/rules.py`, v1.0)

| Rule ID | Pattern | Pressure Domain | Next Executable Command |
|---|---|---|---|
| `HEAP_LIVE_GROWTH` | Sustained live heap bytes/blocks growth (or dominant resident Heap WS without L2) | `resident_ws` | `memory_diag.py diff --group callsite` / `top --domain heap` |
| `HEAP_BACKING_GROWTH` | Heap commit grows while live requested stays flat (or frozen accounting anomaly) | `private_commit` | `memory_diag.py reconcile --domain heap` |
| `POOL_HIGH_WATER` | Pool `used_bytes` drops/holds while `capacity_bytes` stays at high water | `pool_capacity` | `memory_diag.py diff --group pool` |
| `RESOURCE_GROWTH` | Logical/unique native GPU resource growth (excluding retiring lag) | `gpu_budget` | `memory_diag.py diff --group resource` |
| `WC_UNEXPLAINED` | WriteCombine commit/WS unexplained by L3/Engine inventory | `private_commit` / `resident_ws` | `memory_diag.py run --level 3 --target writecombine` |
| `CONFIG_OVERHEAD` | Single config toggle A/B reproducible memory delta | `private_commit` | `memory_diag.py diff --mode config_ab --allow-change <var>` |
| `OVER_CAPACITY` | Pool capacity persists >10x above active usage | `pool_capacity` | `memory_diag.py report --domain engine` |
| `SCENE_RELOAD_RETAINED` | Unloaded/cycle_end baseline steps up across reload cycles | `private_commit` | `memory_diag.py growth --phase unloaded` |
| `SYMBOL_OR_COVERAGE_GAP` | Missing UST stacks, low PDB symbol coverage, or unknown VAD bytes | `coverage_quality` | `memory_diag.py run --level 2 --target heap` |

Rules never claim a confirmed bug, never auto-alter engine configuration, and never auto-run L2/L3 tracing.
