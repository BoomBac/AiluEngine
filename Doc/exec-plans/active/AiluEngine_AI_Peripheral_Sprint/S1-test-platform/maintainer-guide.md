# S1 maintainer guide

## Public API

Python 3.10+ standard library. `platform.py list|validate|run`, `report.py <results.json> [--compare older.json]`,
`capture.py --output <fresh directory> -- <command> <args...>`. `Run-TestPlatform.ps1` is the audited runtime adapter.
See Tools/TestPlatform/README.md for exact wrapper command. `profiles.json` declares quick/full; `--profile`, `--tag`, `--id`,
`--fragment`, `--dry-run`, `--jobs`, explicit `--var` and `--report` are additive runner options. No automatic build/install occurs.

## Ownership

S1 owns manifest/selection/process lifecycle/report format. Cases own their original oracle and expected artifacts. The caller owns the selected
project/build/binaries; adapter paths must exactly match the generated task manifest. Results are immutable evidence in fresh directories.
No Engine, Scene, AssetDB, GPU resource or Editor global state is owned here.

## Lifecycle

Choose own tasks/s1.json paths; configure/build with PeripheralWorkspace when required. Start the adapter through Invoke with the same resource.
The common wrapper holds task/GPU/Desktop lock for the whole adapter lifetime. Every case creates private cwd/TEMP and log files.
Windows supervisor waits on stdin until assigned to a kill-on-close Job, then starts the native workload. Closing the Job kills all descendants
on success, failure, timeout or cancellation. Reports are generated after result persistence and never overwrite earlier reports.

## Threading

CPU cases use ThreadPoolExecutor with explicit jobs 1..16; default 1. GPU/Desktop resource adapters force jobs=1 and rely on the common wrapper
OS lock, not file existence. Do not nest a Desktop adapter inside a Cpu wrapper. No shared task's process/session is attached or terminated.
The Python functions are not an authentication boundary: published runtime launch goes through the audited PowerShell/wrapper entry.

## Data Flow

Version 1 cases.json + explicitly supplied version 1 fragments -> validation -> ids/tags/profile -> declared prerequisites -> child process ->
raw stdout/stderr/native exit -> per-case result.json -> results.json -> summary.json/report.html. Environment inherited by workloads is limited
to documented platform paths/runtime names plus per-case explicitly allowed names. Missing metrics/metadata remain null/unavailable.
Baseline SHA comes from frozen task manifest; source HEAD and machine/Python are recorded separately. Historical metadata is never invented.

## Dependencies

Python only for the tool and fixed tests; PowerShell 7.2+/Git/environment wrapper for the isolated Sprint adapter. Native quick profile requires
four explicitly built CPU executables: RhiDeviceCapsSmoke, DescriptorLifetimeModelSmoke, RhiCommandTypesSmoke, RhiStateMappingSmoke.
The full inventory includes GPU/Editor/Player/Benchmark contracts and UNVERIFIED entries. Full profile is a scope, not a claim all prerequisites exist.
CI draft is JSON syntax valid as YAML and deliberately targets a self-hosted Windows runner labelled ailu-test-artifacts, existing Python launcher
and writable F:/AiluEngine/TestArtifacts. It only runs stdlib fixtures; no SDK/native build, pip restore, GPU or Editor session is assumed.
No live CI dispatch or non-Windows acceptance was run. Other tasks remain independently executable without S1.

## Failure Behavior

Unknown schema/id/placeholder, duplicate ids, namespace collisions and unauthorized environment fields fail validation.
Only explicitly declared unavailable paths/variables become SKIP; runtime nonzero exits remain FAIL with original code. Timeout/CANCELLED/BLOCKED/
UNVERIFIED/WAITING_FOR_RESOURCE/NOT_RUN remain distinct. Aggregate PASS requires nonempty selection and all PASS. Dry-run never starts children.
Native duration differences are factual observations, not performance verdicts. Golden outputs link to original oracles with no generic threshold.
Missing evidence is unavailable and missing historical cases are NOT_RUN. HTML escapes all input and forbids evidence links escaping the run.

## Removal

No global registration, CMake, workflow or architecture file was changed. Revert S1 milestone commits in reverse order to remove tooling.
No Engine runtime ownership cleanup is required. Do not delete evidence/Suite/worktrees or reset another checkout as part of removal.
Future optional shared workflow registration has a separate integration request and rollback.

## Validation

Evidence root: F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-dev-20261125/s1.
Final stdlib tests: reports/m3-20261125/unit-capture-final-pass/{capture.json,stdout.log,stderr.log}, 13 tests PASS.
Real end-to-end quick profile: reports/m3-20261125/quick-profile-final/{results.json,summary.json,report.html}, four native CPU PASS.
M2 history/report evidence: reports/m2-20261125/native-run-e. First 4 PASS+4 SKIP FAIL is retained at m1-20261125/native-run-a.
Default ALL build native stdout/exit evidence: reports/coordinator-build-capture-20261125-01. Engine+Editor PASS; Player is excluded from ALL.
GPU, actual Editor/MCP/native input, Player visual, Release Benchmark, live CI and shared integration are NOT_RUN.

Report output boundary follow-up: Windows final files are reserved with CreateFileW CREATE_NEW|OPEN_REPARSE_POINT and share=0, so dangling links
and competing writers are refused at creation. Raw HANDLE ownership transfers to CRT fd then text stream; each failure path closes its current owner.
If reserving the second output fails, the empty first reservation may remain as failure evidence; no competing path is deleted or overwritten.
Regression evidence: reports/report-exclusive-fix-20261125/windows-capture, 16 tests PASS (original 13 plus links/race/handle ownership).
