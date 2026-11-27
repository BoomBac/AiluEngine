# Ailu ReleaseTools

A standalone .NET 8 report consumer. No engine registration, network calls, telemetry, Player launch or third-party packages.

```text
ReleaseTools summary <producer-report.json> <fresh-output.json> [package-directory]
ReleaseTools history <producer-report.json> <tool-owned-history-directory> [package-directory]
ReleaseTools compare <before-summary.json> <after-summary.json> <fresh-output.json>
```

`dotnet ReleaseTools.dll ...` is equivalent. `summary` and `compare` also write `<output.json>.html` with encoded content, no scripts or remote resources.
AiluBuildUI's native **Report History** picker opens the summary/comparison JSON as a read-only view. Generate/import history with the CLI first;
select a hash-named JSON under the explicit history directory to inspect a historical entry. No implicit global history or project modification.

## Contract and provenance

- Input BuildPipeline report `schema:1`: `buildId`, `project`, `profile`, `success`, `exitCode`, `assetCount`, `cookedCount`, `cacheHitCount`, stages and diagnostics.
- Input PackageManifest `version:1`: assets guid/type/logicalPath and attributed files/path (legacy payload fallback). Manifest and payloads remain read-only.
- Output namespace `kind:ailu.release.summary` / `ailu.release.comparison`, `schema:1`; missing optional values are JSON null.
- Current producer has no `durationMs`. Optional numeric `durationMs` is displayed only if actually supplied; no elapsed-time estimates or defaults.
- `physical_package_bytes`/`physical_file_count`: measured directory contents, including binaries, support files and reports, each physical path once.
- `logical_asset_file_bytes`: each asset's unique attributed files summed; shared files attributed to two assets count twice here. It excludes unattributed support files.
- `types`: logical attributed bytes and asset count grouped by type. These totals are not the full physical package footprint.
- For command=build, nonempty report/Manifest build ids must agree: a later build replacing the same package directory causes an explicit refusal.
- Verify run ids are independent of package build ids. Non-build input/explicit package measurements are tagged `measured-package-only`; missing build ids are `unverified-build-id`.
- Comparison includes counters, physical/logical bytes, duration, changed GUIDs, per-type and per-stage before/after/deltas. Unknown data remains null;
  different project/profile identities are flagged rather than silently merged. Stage bytes are unavailable: the current producer does not attribute bytes per stage.

History is content-addressed by the complete summary (SHA256 filename). Different build ids or inputs cannot overwrite each other; repeated identical import is idempotent.
Writes use a fresh temporary file plus a non-overwriting move; failed writes clean up only their own temporary file. JSON/HTML pairs preflight conflicts; if HTML fails after JSON is written, only that newly created JSON is rolled back. A cleanup failure reports `PARTIAL_OUTPUT` with the remaining JSON path. No automatic retention/deletion.

Malformed JSON, unknown versions, negative numeric counts, missing payloads, unsafe Manifest paths and reparse package entries fail explicitly.
Report summaries measure bytes. The `verify` command delegates authoritative Manifest integrity/hash validation to **AiluBuild verify**; it does not duplicate the engine verifier or S4 asset health scanner.

## Build and tests

Use `Test/ReleaseTools/BuildManaged.ps1` through the coordinator `Invoke -resource Cpu` wrapper with explicit worktree/build/binary/offline/fallback paths.
No shared CMake change is required. The project links `BuildReports.cs` into the UI and standalone tests; the implementation has one owner.
`ReleaseToolsTests.dll <fresh-evidence-root> <real-producer-report> <real-package>` runs strict fixtures plus an independent scan of the actual CPU smoke package.
All test state belongs under `F:/AiluEngine/TestArtifacts/`; no synthetic Player file is executed.
## Portable package verification

`ReleaseTools verify <package> <AiluBuild.exe> <fresh-output.json>` checks safe Manifest/config paths, development source exclusion, declared file presence/size,
x64 root PE import dependencies, then invokes the original CLI hash verifier. JSON/HTML separates static, authoritative hash, runtime and visual evidence.
Output names (including logs) must be fresh. External Windows/CRT/Debug OpenMP imports are listed; this does not prove a clean OS has them installed.
The producer stage-plan contains absolute source paths; it is diagnostic metadata and should be excluded from distribution.

`ReleaseTools prepare-run <package> <run-root> <fresh-run.json>` explicitly prepares a private run copy without starting it.
The original published bytes stay unchanged; only the copy gets player.json.userDataRoot. See the task maintainer guide for the bounded official Player runner.

## Distribution and offline diagnostics

```text
ReleaseTools archive <package> <AiluBuild.exe> <fresh-portable.zip>
ReleaseTools install <package> <AiluBuild.exe> <target> <fresh-receipt.json>
ReleaseTools uninstall <owner-marked-target> <fresh-receipt.json>
ReleaseTools project-export <project.ailuproject> <fresh-inventory.json>
ReleaseTools crash-bundle <explicit-request.json> <fresh-output.zip>
```

Install/archive require authoritative CLI verification. Installation uses a target-path Local Mutex, SHA256 owner inventory and sibling staging;
upgrades retain the previous tree. Conflicting user modifications reject upgrade. Uninstall removes only unchanged owned files and retains user files;
partial IO failure reports owner/retry state. No system registry, PATH, global install or process termination is involved.
Archives include a SHA256 inventory and exclude producer source-path staging metadata/local logs. Project export lists only descriptor/Assets/Config.

Crash requests use schema 1, explicit `files:[{path:...}]`, optional `redact_roots`, explicit version fields in `environment`, and
`include_unredacted_dumps:false` by default. Text redaction is best effort. Raw dumps are omitted unless explicitly opted in;
then they are clearly named `unredacted-dumps`, never described as sanitized. Every bundle requires manual review before sharing.
No network, telemetry, automatic user-data scan or crash handler is added. Limits and failure/recovery commands are in the S6 maintainer guide.
