# S2 maintainer guide

## Public API

- Existing extension commands remain compatible. New commands: `ailuShader.compilePass`, `analyzeCurrentShader`, `generateDocumentation`, `cacheStatistics`.
- Compile optionally accepts `{pass_index, field_key, profile}`; it validates against current parsed metadata and returns the real result. No argument uses normal selection UI.
- Standalone built JavaScript CLIs: `compiler_cli.js @request.json`, `analysis_cli.js @request.json`, `workflow_cli.js docs|cache @request.json` under `Tools/AiluShaderTools/out/src`.
- Every input/output format is task-owned schema 1. Missing/unknown versions are rejected. Inputs, paths, entries, profiles and macros are explicit.
- `Compile(request, signal?, on_started?)` owns one shell-free DXC process; optional start callback observes its actual PID. Result records started/status/exit/artifact/hash/diagnostic provenance.
- See the extension README for request fields, settings, support matrix, CLI exits, installation and removal.

## Ownership / Lifecycle

- VS Code owns documents. The extension owns the document index, debounce timers, include closures, diagnostic collections, output channels, panels and in-flight controllers.
- Include/index results are generation-checked. Closing/changing roots invalidates old async results; include edits rebuild only already-open dependent roots. `.hlsli` and configuration changes are handled.
- Only open roots and the latest explicit compile per open URI are retained. Close events clear that URI; late compile results cannot repopulate closed/reopened state.
- Unload cancels controllers, clears maps/timers and disposes panels/collections. Compile cancellation kills only its owned child and waits for close before reporting.
- VS Code outputs default to extension global storage (`outputs`); an explicit absolute output setting overrides it. Each operation creates a unique run folder.
- CLI requests still require explicit absolute output paths. Acceptance evidence alone is restricted to task directories under `F:/AiluEngine/TestArtifacts`.
- Empty DXC configuration searches the active document workspace SDK, then absolute PATH entries. Explicit invalid paths give a setting-specific error.
- No producer cache or source is rewritten by analysis; cache input/output overlap checks remain enforced.

## Threading / Data Flow

Node/VS Code extension-host asynchronous filesystem and process APIs only; no engine threads, global singleton or new service.
Current source → existing schema/metadata parser → bounded lexical includes/entries/Pass lists. Explicit settings + selected Pass → DXC argv → UTF-8 `-Fe` diagnostics/DXIL/result.
Actual bytecode → `dxc -dumpbin` → raw dump/hash/line-based reflection fields. Explicit keyword groups → BigInt theoretical count + cancellable bounded enumeration.
Current-source/bytecode hashes verify explicit compile records; include revisions/runtime variant equivalence are not inferred. JSON/escaped standalone HTML drive the diagnostics Webview.
Documentation consumes shared lexical metadata field parsing; cache statistics consume directory metadata and never infer runtime cache structure.

## Dependencies

Existing package-lock devDependencies, Node, an existing DXC path and optional installed VS Code runtime. No new npm/library/system dependency or download was introduced.
The verified SDK is DXC 1.7.2308.7. It lacks usable native `@response`; the tool expands its own versioned JSON request to argv and logs a copyable PowerShell command.
Windows ACP console output may corrupt Unicode filenames; navigation reads the explicit UTF-8 diagnostic file. Runtime engine APIs, CMake and HLSL remain read-only.

## Failure Behavior

- Failed/cancelled/timed-out compiles expose no successful artifact; missing DXC is an environment error. Source modifications during compile make source provenance unavailable.
- Conditional/macro/missing/cyclic includes are explanatory Information diagnostics; no preprocessor truth is guessed. Back-edges remain in full graph and are excluded only from the DAG view.
- Unreadable/unknown reflection/cache data are unavailable; omitted fields are null. Unbounded resource counts retain their own kind. Nested layout inference is unsupported.
- Variant enumeration has a global per-report budget and asynchronous cancellation points; theory and verified explicit compilations are separate.
- Cache inputs/outputs cannot overlap, links are skipped, budgets/errors mark totals incomplete, and unavailable totals are null. No cleanup/repair operation exists.
- Tool exceptions stay within the extension/CLI. No Engine data flow, runtime format or shared registration is changed.

## Removal / Integration

Uninstall `ailu.ailu-shader-tools` from the intended VS Code profile. The isolated smoke uninstalls only its private copy. Remove task output separately if desired; the tool never deletes Engine caches.
To roll back source, revert this branch's milestone commits in reverse order. No shared CMake/menu/AutomationRegistry glue is needed; no merge/push was performed.
The task plan remains in its authorized active path for coordinator review; archival outside the Write Allowlist is left to the maintainer.

## Validation

Suite baseline `7d079cd1cc8000bdf677fcb07db1a1477c5ef8a8`; branch `codex/ai-peripheral/ai-peripheral-dev-20261125/s2`.
Evidence root: `F:/AiluEngine/TestArtifacts/AI-Peripheral-Sprint/ai-peripheral-dev-20261125/s2`.
Use `Test/ShaderTools/Run-Acceptance.ps1` through `PeripheralWorkspace -action Invoke -resource Cpu`, explicit evidence/dxc, and `-package`.
Use `Run-VsCodeSmoke.ps1` through `Invoke -resource Desktop` with the uniform lock. It installs a real VSIX into private user-data/extensions and loads a separate harness ID; the target runs from the installed package, not developmentPath.
Use `-default_output` to omit both output/DXC settings and copy the existing SDK into the private fixture workspace.
The harness checks every packaged JS module hash, all commands, actual providers/edits/configuration/compilation/report Webview/docs/cache and dependent invalidation, then uninstalls the private package.
Command API smoke, native keyboard/mouse, native visual acceptance and GPU preview are recorded separately. The first version does not implement GPU preview.
Per-stage exact evidence and known failures are maintained in `progress.md`; C++ build is N/A for this TS-only write set.

## Metadata coloring compatibility (0.1.3)

`syntaxes/ailu-metadata.tmLanguage.json` injects into the existing `source.hlsl` syntax grammar, restricted to metadata blocks.
It adds theme scopes without registering/replacing another HLSL semantic token provider. Existing text decorations remain a compatibility layer.
`onDidChangeVisibleTextEditors` refreshes decorations when a restored/split editor becomes visible. Existing owner/disposal contracts remain unchanged.
Run `Test/ShaderTools/Run-HighlightGrammar.ps1` through Invoke Cpu with explicit existing VS Code app root/code executable/HLSL grammar and a task evidence directory.
The runner uses only the local VS Code bundled TextMate/Oniguruma, checks both baseline and injected grammars, and fails on token regressions outside metadata.
For installation, pass `--profile cpp` when that is the workspace profile; a successful Default install does not prove the active profile was updated.
