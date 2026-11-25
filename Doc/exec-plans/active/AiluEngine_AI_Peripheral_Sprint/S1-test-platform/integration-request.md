# S1 integration request — optional registration only

## Current boundary

Independent CLI/profile/report Gate passed without changing any shared file. No core API or CMake integration is required for Python tooling.
This batch does not merge other task fragments or apply cross-task registration. External report entry is the local report.html path returned by
`report.py` / adapter `-Report`; it is usable offline now. No Editor Test Window or global menu is claimed to exist.

## Optional shared file and minimal diff

- New shared file `.github/workflows/test-platform.yml`: copy the exact standalone draft from `Tools/TestPlatform/ci-workflow.yaml`.
  The file uses JSON syntax (valid YAML); do not edit existing workflows or add native/GPU jobs. Path filters are only Tools/TestPlatform and
  Test/TestPlatform. Read-only repository permission, timeout 5 minutes, self-hosted Windows/ailu-test-artifacts labels, Python stdlib tests.
- No Engine/Test/Tools/root CMake modification, AutomationRegistry change or Editor global registration is requested in this delivery.
- Architecture update is not needed for Engine behavior; maintainer can link Tools/TestPlatform/README.md from an existing tooling index later.

## Call direction and exact validation

Workflow -> Python unittest -> fixed test processes/reports. No Engine service/global session, network restore or hidden native SDK dependency.
The self-hosted label contract is explicit: Windows, existing `py -3`, writable F:/AiluEngine/TestArtifacts. CI artifact directory is unique by run id
and attempt. Actual CI is NOT_RUN; local draft parse/structure and same stdlib test command passed.

For local Sprint validation, use own tasks/<task>.json and the exact matched-resource Invoke/Run-TestPlatform.ps1 command in README.
Final acceptance: `-Profile quick -Jobs 3 -Report`; verify results.json PASS with 4 cases, native exits 0, report.html/summary.json present.
Stdlib test command: `<python> -B -m unittest discover -s <worktree>/Test/TestPlatform -p '*_test.py'` through Cpu Invoke/capture.py.

## Rollback and conflicts

Maintainer alone applies the new workflow file after review. Remove only `.github/workflows/test-platform.yml` to roll back that glue.
No existing registry or CMake conflict. Potential conflict: another new workflow at the same path or an unsuitable self-hosted runner label.
Do not automatically add GPU/Editor capabilities, install dependencies or mark CI PASS without an actual run.

## Fragment handoff

Other task owners may independently emit version 1 fragment files and run their own CLI/tests. S1 only consumes fragments explicitly supplied
with `--fragment` after maintenance integration. No fragment from S2/S4/S7 was imported in this batch; only local simulated schemas were tested.
