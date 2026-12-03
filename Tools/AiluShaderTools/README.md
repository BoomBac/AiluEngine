# Ailu Shader Tools

VS Code support for AiluEngine's HLSL metadata comments. The extension attaches
to the existing `hlsl` language and does not replace an HLSL IntelliSense
extension.

It provides:

- Schema-driven pass key and enum value completion;
- Blend and Stencil nested completion;
- Asynchronous cross-include shader entry completion and precise F12 navigation;
- Document outline listing Pass fields and keyword groups;
- Hover documentation for metadata;
- Per-field semantic highlighting for pass metadata and Properties types/annotations;
- Structural, key, value, duplicate-field and keyword diagnostics;
- `ailupass` and `ailuinfo` snippets;
- Commands to validate, normalize legacy aliases, and insert a pass.
- Explicit DXC compilation, a diagnostics Webview, conservative configurable lint, documentation generation and read-only shader cache statistics.

Build and test from this directory:

```text
npm install
npm test
npm run package
```

The schema is stored in `schema/shader_meta_schema.json`. Metadata uses `//info begin` and comparison `Never`; the retired spellings are no longer accepted.
Cull `none` remains an accepted alias reported as a hint; generated
completion uses the canonical spelling.

Include navigation reads only the current file's reachable includes, with a 256-file / 64-level bound and no workspace scan. Set
`ailuShader.includeDirectories` to explicit absolute search roots for angle includes or external headers. Conditional branches and
include guards are not evaluated: missing/macro includes and cycles are information diagnostics, not compiler errors. Overloaded entry
names return all matching source locations. Closed/changed documents discard stale asynchronous results; extension disposal cancels timers.

Blend diagnostics accept the engine's existing two color factors or four color/alpha factors. No shader metadata producer is changed.

## Explicit DXC source compilation

`Ailu Shader: Compile Parsed Pass` chooses an entry from parsed metadata. Configure an optional `ailuShader.dxcPath` (otherwise the active workspace SDK and PATH are searched), optional `compilerOutputDirectory`,
`includeDirectories`, `compileDefines`, and stage-keyed `compileProfiles` (`vertex` / `pixel` / `geometry`). Unconfigured profiles prompt
for an explicit shader model. Save the document first. The command exposes cancellation, compiler diagnostics in Problems, and a
copyable PowerShell command in **Ailu Shader Compiler**. Runtime macros and runtime variant equivalence are unsupported.

The independent CLI also accepts CS entries and supports a versioned JSON response input:

```text
node Tools/AiluShaderTools/out/src/compiler_cli.js @F:/AiluEngine/TestArtifacts/<task>/request.json
```

```json
{
  "schema": 1,
  "dxc_path": "F:/path/to/existing/dxc.exe",
  "source_file": "F:/path/to/shader.hlsl",
  "output_root": "F:/AiluEngine/TestArtifacts/<task>/compiler",
  "entry": "VSMain",
  "profile": "vs_6_6",
  "defines": ["EXPLICIT_DEFINE=1"],
  "include_directories": ["F:/path/to/includes"],
  "timeout_ms": 30000,
  "language_version": "2021"
}
```

Only schema 1 is accepted. `language_version` is optional; all other shown fields are required. Each invocation creates a unique
directory containing the request, argv, logs, result and successful DXIL. Failure/cancellation/timeout return no successful artifact;
the owned child is reaped before return. CLI exits are 0 success, 1 compiler/timeout failure, 130 cancellation, and 2 invalid request or
environment error. Missing DXC is an environment error, never a passing compile. CLI requests require an explicit absolute output directory.
In VS Code, an empty `ailuShader.compilerOutputDirectory` uses the extension's global storage (`outputs` subdirectory); an explicit absolute
setting overrides it. Compilation, diagnostics, documentation and cache reports each create a unique run folder and preserve existing files.
Acceptance runners keep their own evidence under `F:/AiluEngine/TestArtifacts`; this is not a product path restriction.

The verified local DXC 1.7.2308.7 does not advertise native `@file` in its help and rejected UTF-8/UTF-16 native response probes.
The **tool's JSON response input** is expanded to a shell-free argv call; this does not claim native DXC response support. `-Fe` with
explicit UTF-8 output preserves non-ASCII source paths for diagnostics even on a Windows ANSI console. Logs retain the exact command.

## Reflection, source includes and variants

The independent report CLI reads an explicit analysis JSON request (schema 1):

```text
node Tools/AiluShaderTools/out/src/analysis_cli.js @F:/AiluEngine/TestArtifacts/<task>/analysis-request.json
```

Required fields are `source_file`, `output_root`, `include_directories`, `passes`, `variant_budget` (1–10000 total across passes), and
`compiled_results` (absolute `result.json` paths). A pass has `name` and `groups`, for example
`{"name":"Main","groups":[["_","FOG"],["_","DEBUG"]]}`. `dxc_path` and `bytecode_file` are optional explicit inputs for real DXC dump reflection.

Each run writes escaped standalone HTML, JSON, request and raw reflection dump evidence. Reflection fields retain their dump line and
SHA256 provenance; missing member sizes are null, and unbounded resource counts retain an explicit `unbounded` kind. Offsets are raw
DXC declaration-scope values: nested layout inference is unavailable. Unknown/unreadable reflection and runtime cache information are
`unavailable`, never zero. No runtime cache is scanned or modified.

The lexical include graph records condition text, missing/macro includes and cycle back-edges; only the separate `dag_edges` view drops
cycle edges. Branch/guard truth is not evaluated. Navigation and reports share this bounded asynchronous scanner. Variant theory uses
exact integer counts, while enumeration has a total budget and yields for cancellation. Actual compile records are shown separately:
they require matching current root-source and bytecode hashes, and retain explicit entry/profile/defines. Include revision and runtime
variant equivalence remain unavailable, so these records are not claimed as runtime cache hits or complete runtime variants.

## Workflow and installation

Build with the existing lockfile (`npm ci`, then `npm test` and `npm run package`). For isolated acceptance use the repository's
`Test/ShaderTools/Run-Acceptance.ps1` through `PeripheralWorkspace.ps1 -action Invoke -resource Cpu`, with explicit evidence and DXC paths.
No new runtime npm dependency is required. Resource-scoped settings can be saved in the task workspace's `.vscode/settings.json`.

Install a local VSIX with the existing VS Code CLI, using your intended profile or a private task profile:

```text
code --user-data-dir F:/AiluEngine/TestArtifacts/<task>/vscode/user-data --extensions-dir F:/AiluEngine/TestArtifacts/<task>/vscode/extensions --install-extension F:/path/to/ailu-shader-tools.vsix
code --user-data-dir F:/AiluEngine/TestArtifacts/<task>/vscode/user-data --extensions-dir F:/AiluEngine/TestArtifacts/<task>/vscode/extensions --uninstall-extension ailu.ailu-shader-tools
```

The Command Palette offers **Compile Parsed Pass**, **Open Diagnostics View**, **Generate Documentation**, and **Read Cache Statistics**,
alongside the existing validate/normalize/insert commands. Compile uses the selected metadata entry and explicit profile/defines; the
diagnostics view consumes the current source and the latest successful explicit compile, when available. Scripts are disabled in the
Webview; foreground/background/borders use VS Code theme colors with standalone HTML fallbacks. `ailuShader.lintSeverity` is `off`,
`hint` (default), `information`, or `warning`. Conservative rules flag only repeated Pass names and keywords repeated across source groups.

Independent documentation and cache CLIs do not require VS Code or load its API:

```text
node Tools/AiluShaderTools/out/src/workflow_cli.js docs @F:/AiluEngine/TestArtifacts/<task>/docs-request.json
node Tools/AiluShaderTools/out/src/workflow_cli.js cache @F:/AiluEngine/TestArtifacts/<task>/cache-request.json
```

Documentation requests contain `schema:1`, `source_file`, `output_root`; cache requests contain `schema:1`, `cache_directory`, `output_root`
and optional `max_files`. Paths are explicit and absolute. Reports cannot overlap cache input. Statistics read only directory/file metadata,
skip links, report logical bytes rather than disk allocation, and mark partial/cancelled scans incomplete. Missing roots use null totals.
Cache CLI exits 0 only for available complete statistics, 1 for unavailable/partial, and 2 for invalid requests. No cache repair or cleanup exists.

For command automation, `ailuShader.compilePass` optionally accepts `{pass_index,field_key,profile}` and returns its real CompileResult;
all selections are matched against parsed Pass entries. Without arguments it uses the normal QuickPick/profile prompt. There is no test
success override. Cache statistics optionally accepts an explicit directory. Closing a document or unloading the extension cancels owned
compiles and discards late results. Analysis/cache work is cancellable; extension-owned controllers and panels are disposed at unload.

| Capability | Support / evidence boundary |
|---|---|
| Metadata, aliases, include navigation, Pass outline | Fixtures, 81 repository shaders, actual installed VSIX providers |
| VS/PS/CS source compilation and diagnostics | Real local DXC 1.7; explicit settings; UTF-8 diagnostic artifact |
| Reflection/register/layout | Actual dump fields and raw line/hash evidence; omitted sizes/nested inference unavailable |
| Include graph / Variant browser | Lexical conditions/cycles; bounded theory enumeration; actual explicit compilations separate |
| Documentation / cache statistics | Standalone CLIs; read-only inputs; no runtime cache decoding |
| VSIX install / activate / commands / uninstall | Real VS Code Insiders private profile and extension host API smoke |
| Runtime variant/cache equivalence | Unsupported |
| Native keyboard/mouse / manual visual acceptance | Not run; API smoke is recorded separately |
| GPU Playground preview | Not implemented; first version is offline compile plus verifiable artifacts |

Known packaging warnings for this existing extension are the absent repository and LICENSE fields/files; they do not prevent VSIX creation.

Metadata keys and values also use a TextMate injection into the existing `source.hlsl` grammar. This retains field colors when editor rendering
ignores text decorations, and keeps ordinary HLSL comments/code outside the metadata block unchanged. It does not replace another HLSL language server.
The extension needs an HLSL syntax grammar supplied by VS Code or an existing HLSL extension for injection coloring.

For old shader sources and project assets, use `Scripts/MigrateAssetSpellings.py` from the engine checkout (Python 3.12+).
The default invocation is a dry run. `--apply --backup-dir <new-directory-outside-project>` changes only dependency enum values in
`_header._dependencies` and retired metadata spellings in active HLSL info blocks, preserving UTF-8 BOM, line endings and unrelated bytes.
Run `--check` afterward to verify idempotence. Do not migrate generated caches: the tool skips `Library`, `Intermediate`, `Build`, `Saved`, `Ext` and `node_modules`.

Tests can compile TypeScript outside the checkout with `tsc --outDir <artifact>/out --typeRoots <dependencies>/node_modules/@types`.
Copy `schema/` beside that `out/` directory and set `SHADER_TOOLS_COMPILED_ROOT=<artifact>/out`, `SHADER_TOOLS_REPOSITORY_ROOT=<checkout>` and
`SHADER_TOOLS_EVIDENCE=<artifact>/evidence` before running `node test/run-tests.js`; `SHADER_TOOLS_DXC` optionally enables real compiler checks.
