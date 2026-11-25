# Test Platform

Python 3.10+ standard library CLI. No package install/build occurs by default. M0's temporary Node inventory implementation was replaced by
this single Python validator in M1, so manifest rules cannot drift. Use the explicit owning worktree interpreter/script paths from any cwd.

```powershell
& $python -B "$worktree/Tools/TestPlatform/platform.py" list --tag CPU
& $python -B "$worktree/Tools/TestPlatform/platform.py" validate --var "worktree=$worktree"
```

Version 1 `cases.json` records id/category/resource/verification, argument arrays, cwd/timeout, targets/required paths, explicitly allowed env,
original oracle source and artifact expectations. `VERIFIED` means argument/ownership inspection, not workload acceptance. UNVERIFIED never runs.
Unknown schema/id/placeholder, duplicate id and undeclared environment injection are errors. Allowed variables: worktree/binaries/build/project/
output/fixture/editor/mcp/python. Only declared missing paths/placeholders become SKIP. Runtime failure, abnormal exit, timeout and cancellation
retain their own result. No missing value is converted to zero. Empty selection is NOT_RUN. Native exit code remains separate from suite status.

The 12 entries derive from CMake targets, native main/wmain, PowerShell parameters and Benchmark argparse at the frozen baseline. CPU-only Player
bootstrap does not prove Player visual acceptance. The legacy panel runner touches checkout config and the benchmark needs Release prerequisites;
both remain UNVERIFIED. Existing executables own their assertions; no performance/visual threshold is added or reinterpreted.

Use the coordinator's wrapper, with EXACTLY the SAME resource in Invoke and the audited adapter. Never wrap a Desktop/Gpu adapter as Cpu.
The wrapper owns the common OS resource lock throughout the run; the adapter serializes non-CPU cases. CPU jobs are configurable (1..16).
Every selected case gets a fresh cwd, TEMP, stdout/stderr and result.json. Windows workload trees enter a kill-on-close Job before execution.

```powershell
$tool = 'C:/Users/BoomBac/OneDrive/AiluEngine/Scripts/Parallel/PeripheralWorkspace.ps1'
& $tool -action Invoke -suite_root $suite -task s1 -resource Cpu `
    -command_path "$worktree/Tools/TestPlatform/Run-TestPlatform.ps1" -command_args @(
      '-Python', $python, '-Resource', 'Cpu', '-Output', $fresh_output,
      '-Worktree', $worktree, '-Binaries', $binaries, '-Build', $build, '-Project', $project,
      '-Tags', 'core-smoke', '-Jobs', '3')
```

Use actual tasks/s1.json paths; output must be a fresh directory under F:/AiluEngine/TestArtifacts. `core-smoke` explicitly selects four baseline
ALL targets; other required targets are listed but not automatically built. Optional `-Ids`, `-Tags`, `-Manifest`, `-DryRun` select inventory cases.
Raw CLI `run` refuses execution outside the adapter; dry-run is allowed and never launches a child. Resource ownership is a caller contract and
must not be inferred from the adapter's declaration alone. GPU/Editor workflows still require coordinator scheduling and wrapper lease.

Reports: run `python -B Tools/TestPlatform/report.py <results.json> --compare <older-results.json>` through the CPU Invoke wrapper. This writes
summary.json/report.html next to results.json without overwriting existing reports. HTML is standalone, escapes all input and only links relative
local evidence; missing files say unavailable. Durations and statuses are observations; the tool creates no performance/golden threshold.
Run metadata records frozen baseline (task manifest), source HEAD and machine/Python. Old runs without metadata display unavailable.

For durable native console capture, `capture.py --output <fresh-evidence-dir> -- <command> <args...>` redirects actual child handles to stdout.log/
stderr.log and records the original exit in capture.json. This is useful when a wrapper child inherits console handles and evades Tee/Transcript.

M3 profiles: adapter `-Profile quick -Jobs 3 -Report` selects the four actual CPU targets and generates reports after execution.
`full` selects the complete registered inventory and requires a non-CPU wrapper lease; missing targets/UNVERIFIED contracts retain their states.
Full profile has NOT been executed or accepted. `--fragment`/`-Fragments` is explicit opt-in; see fragments.md for namespace and ownership contract.
The optional ci-workflow.yaml is a JSON-formatted YAML draft only; it was syntax/structure checked locally, not installed or dispatched.
See the task maintainer-guide.md and integration-request.md for ownership, lifecycle, failure behavior and optional shared workflow glue.
