# Test Platform

Dependency-free Node.js 20+ CLI. Run from any directory with explicit paths:

```powershell
node Tools/TestPlatform/platform.mjs list
node Tools/TestPlatform/platform.mjs validate --var worktree=F:/path/to/own/worktree
```

`cases.json` is a version 1 execution manifest. Each case records an id, category, resource, verification, argument array, working directory,
positive timeout, required targets/paths, environment, original oracle source and artifact expectations. Commands never use a shell string.
`VERIFIED` means the argument/ownership contract was inspected, not that its workload passed. `UNVERIFIED` entries cannot run.
Player bootstrap is a CPU runtime-project contract check, not Player visual acceptance. The benchmark and old Editor runner remain discoverable
but unavailable for automatic execution until their isolation prerequisites are audited. No external fixture or global MCP session is inferred.

Allowed variables are `worktree`, `binaries`, `build`, `project`, `output`, `fixture`, `editor`, `mcp`, `python`. Unknown placeholders/schema/id
and duplicate ids are errors. Validate always checks syntax and oracle source existence when worktree is supplied; supplying multiple variables
also checks all selected path expansions. Required binaries need not exist for inventory validation: building is a separate action.

The initial 12 entries were checked against `Test/CMakeLists.txt`, the native `main`/`wmain` implementations, PowerShell param blocks and
`RunBenchmark.py` argparse/BenchmarkCases.json at SHA `7d079cd1cc8000bdf677fcb07db1a1477c5ef8a8`. Existing executables own their assertions.
The platform does not reinterpret benchmark thresholds or replace visual, transport or numeric acceptance.
