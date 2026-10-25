# String/Path/Unicode ExecPlan — Progress / Resume State

> **唯一进度文件**。初始化时所有工作 `TODO`；计划编写期间没有执行任何仓库修改、构建或测试。

## Current Milestone

- Milestone: `M4 — Import & Shader`
- Status: `IN_PROGRESS`
- Current Task: `T4.3 — glTF / 资源 URI / 依赖的分层处理`
- Branch: `master`
- Base SHA: `8961d3c145e0b2668af300b6d27a42bda704eb6f`
- Last Verified SHA: `8961d3c145e0b2668af300b6d27a42bda704eb6f` (working tree changes included)
- Working tree dirty files (unowned): M0 and M1 files listed by `git status --short`
- Environment: Windows 11 build 26220, PowerShell 7.5.3, CMake 4.3.0, MSVC/MSBuild 18.12.2, Windows SDK 10.0.26100.0
- Last Update: `2026-10-24`

## Progress

| Milestone | Status | Tasks | Evidence | Gate |
|---|---|---|---|---|
| M0 Audit & Baseline | PASSED | T0.1–T0.5 | `StringEncodingSmoke`, full Debug build | AUD-01..06 |
| M1 Encoding Core | PASSED | T1.1–T1.5 | `StringEncodingSmoke`, full Debug build | ENC-01..10 |
| M2 Path & IO | PASSED | T2.1–T2.6 | `PathEncodingSmoke`, full Debug build | PATH-01..12 |
| M3 Asset & Resource | PASSED | T3.1–T3.7 accepted | Frozen replay, 125-asset inventory, FBX identity/cook tests, Player PIX close tests, Debug build | User acceptance on 2026-10-24; remaining checks explicitly deferred below |
| M4 Import & Shader | IN_PROGRESS | T4.1–T4.6 | T4.1 Editor build; T4.2 dependency-path smoke | IMP-01..10 |
| M5 Log & Editor UI | PASSED | T5.1–T5.7 accepted | Log/EditorLogService smoke; explicit user acceptance | UI-01..13 |
| M6 Full Regression | IN_PROGRESS | T6.1–T6.3 | Static audit, full Debug, test-target build and regression matrix | FIN-01..10 |

### Task checkpoint

| Date | Task | Files changed | Exact command / exit | Test IDs result | Evidence path | Commit SHA | Next |
|---|---|---|---|---|---|---|---|
| 2026-10-24 | T4.1 | DXC/FXC compile descriptor and callers | `cmake --build --preset build-debug --target Editor` / 0 | IMP-01..02 implementation compiled; runtime fixture pending | `Engine/Inc/RHI/DX12/D3DShaderCompiler.h`; `Engine/Src/RHI/DX12/D3DShaderCompiler.cpp` | — | T4.2 |
| 2026-10-24 | T4.2 | Native shader dependency normalization and registry smoke | `cmake --build --preset build-debug --target ShaderDependencyPathSmoke` / 0; `ShaderDependencyPathSmoke.exe` / 0 | IMP-03..04 PASS | `Test/ShaderDependencyPathSmoke.cpp` | — | T4.3 |

## Decision Log

| ID | Date | Decision | Reason / Alternative |
|---|---|---|---|
| D001 | 2026-10-23 | 引擎文本以 UTF-8 `String` 为主，路径专用 `Path` | 避免字符串任意转换及 C++20 `char8_t` 大范围传播 |
| D002 | 2026-10-23 | `AssetPath` 与 `SystemPath` 语义分离，迁移须保留旧数据 | 资产键、GUID、序列化是高风险路径 |
| D003 | 2026-10-23 | DXC / Win32 原生 `WString` 合法保留 | API 对外格式本身要求 UTF-16 |
| D004 | 2026-10-23 | 先做只读审计、旧项目 fixture，再修改类型 | 避免只编译成功但资产失踪 |

后续决策 append-only，写明源代码位置、真实证据、备选方案与风险；不要改写过去决策。

## Surprises & Discoveries

- 初始静态观察：`ResourceMgr.h` 中 `AssetPath` / `SystemPath` 均为 `WString`；`Asset::_asset_path` 也为 `WString`。
- 初始静态观察：`Path.cpp` 的多次分隔符合并可能破坏 UNC；需先重现。
- 初始静态观察：UI 输入 `ToChar(...)[0]` 可能截断多字节 UTF-8；需先重现。
- 初始静态观察：`ToWChar` / `ToChar` 对非法输入返回空串，没有可区分的错误状态。
- 实施期间的新发现：`待填写`。

## Validation

| Date | Milestone/Case | Fixture | Exact command | Exit / Result | Evidence | Notes |
|---|---|---|---|---|---|---|
| 2026-10-23 | M0 / AUD-01..06 | M0 fixtures + isolated temp path | `StringEncodingSmoke.exe` + `cmake --build --preset build-debug` | PASS / 0 | `Test/StringEncodingSmoke.cpp` | `8961d3c145e0b2668af300b6d27a42bda704eb6f` working tree | M1 |
| 2026-10-23 | M1 / ENC-01..10 | UTF-8/UTF-16 in-memory cases | `StringEncodingSmoke.exe` + `cmake --build --preset build-debug` | PASS / 0 | `Test/StringEncodingSmoke.cpp` | `8961d3c145e0b2668af300b6d27a42bda704eb6f` working tree | M2 T2.1 |

### Regression snapshots

| Item | Before | After | Evidence / Interpretation |
|---|---|---|---|
| UTF-8 ↔ UTF-16 round-trip | M0 wrappers | M1 strict APIs and wrappers | ENC-01..03, ENC-10 pass; no asset migration in M1 |
| Resource GUID / URI matches | NOT RUN | NOT RUN | — |
| Asset/Scene serialized golden files | NOT RUN | NOT RUN | — |
| Shader dependency keys | NOT RUN | NOT RUN | — |
| DDC/artifact stable cache key | NOT RUN | NOT RUN | — |
| Unicode OS filename + UNC | NOT RUN | NOT RUN | — |
| Editor Chinese/emoji input and clipboard | NOT RUN | NOT RUN | — |
| Win32/DXC boundary | Existing wrapper behavior | Strict Win32 conversion implementation | M1 verifies Win32 conversion only; DXC integration remains M4 |

## M0 execution record

- Date: `2026-10-23`.
- Base SHA / verified source revision: `8961d3c145e0b2668af300b6d27a42bda704eb6f`; validation used the working tree
  containing only the M0 files listed by `git status --short`.
- Environment: Windows 11 build `26220`, PowerShell `7.5.3`, CMake `4.3.0`, MSVC/MSBuild `18.12.2`, Windows SDK
  `10.0.26100.0`, configure preset `debug`, fixed build root `F:\AiluEngine\build\debug`, artifact root
  `F:\AiluEngine\artifacts`.
- AUD-01: PASS. Git SHA, clean starting tree, configure/build presets and fixed roots recorded in
  `migration-inventory.md`.
- AUD-02: PASS. Static scan recorded `6513` String/WString-related matching lines, `392` conversion-call lines,
  `136` filesystem/path-related lines and `5` CreateFileA/W lines; the high-risk rows are in `audit-matrix.csv`.
- AUD-03: PASS. Isolated UTF-8 logical-asset fixture exists at `Fixtures/asset_document_baseline.json` and retains
  GUID, URI, dependency and cache-key values without touching user assets.
- AUD-04: PASS for the native filesystem fixture. `StringEncodingSmoke` created and removed a unique temporary
  directory with a Chinese/Japanese/emoji filename; UNC formatting is recorded as a known M2 baseline risk.
- AUD-05: PASS. `StringEncodingSmoke.exe` exited `0`; full `cmake --build --preset build-debug` exited `0` and produced
  `F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe`.
- AUD-06: PASS. `migration-inventory.md` assigns ownership and migration stages; no business string/path type was
  changed in M0. The next gated entry point is `T1.1` in `m1-encoding-core.md`.
- Runtime baseline observations: invalid UTF-8 currently returns a non-empty conversion result, embedded NUL input is
  truncated by the NUL-terminated adapter, and repeated separators collapse an UNC prefix to `/server/...`.
- Direct `FileManager::WriteFile` with a temporary wide Unicode path was not accepted as M0 evidence because the first
  trial blocked inside the existing API. The passing smoke therefore uses `std::filesystem::path` native IO; FileManager
  wide-path behavior remains an explicit M2 reproduction item.

## M0 evidence files

- `Test/StringEncodingSmoke.cpp`
- `Doc/exec-plans/active/AiluEngine_String_Encoding_ExecPlan/audit-matrix.csv`
- `Doc/exec-plans/active/AiluEngine_String_Encoding_ExecPlan/migration-inventory.md`
- `Doc/exec-plans/active/AiluEngine_String_Encoding_ExecPlan/Fixtures/asset_document_baseline.json`
- `Doc/exec-plans/active/AiluEngine_String_Encoding_ExecPlan/Fixtures/path_cases.json`

## Blockers

- The direct `FileManager::WriteFile` wide-path trial is deferred to M2 because it blocked; native filesystem IO,
  the smoke target, and the full Debug build completed successfully.

- 当前计划生成环境不具备用户本地 Windows/MSVC/Editor 运行环境，所有真实编译、DXC 和 UI 实测尚未进行。
- 当前仓库的 CMake preset 中固定构建盘符；M0 需验证本地环境是否已有相应配置，不能擅改 `AGENTS.md` 的默认 build 命令。

## Next Step

M0 is complete. M1 is in progress at `T1.2` in `m1-encoding-core.md`; do not treat the initial planning bullets below as current
execution state.

1. 定位本地仓库并记录 `git status --short`、`git rev-parse HEAD`。
2. 打开 `m0-audit-baseline.md`，仅执行 `T0.1`，分类收集核心字符串/路径使用情况和最小调用链。
3. 如果可行，建立非破坏性 fixture 和 Debug 构建基线；未通过测试留在 M0。

## Known Follow-ups

- 完整中文输入法 composition、复杂 grapheme editing 暂不包含在基础编码统一的门禁内，后续可独立立项。
- 真正长期稳定的编码/路径规则最终同步 `Doc/architecture/`。

## Outcomes

M0 implementation and acceptance evidence are complete. No business string/path type was migrated in this milestone;
M1 is the next implementation stage.

- `Plan created; implementation NOT STARTED`。
- 后续每阶段填入：已改 API、兼容性结论、执行命令、证据文件、SHA、回归与保留的问题。

## M1 execution record

- Status: `PASSED`; M2 `T2.1` is the next gated task.
- T1.1 changed `Engine/Inc/Framework/Core/String.h` comments and added
  `Engine/Inc/Framework/Core/StringEncoding.h`. Existing string aliases remain unchanged.
- T1.1 compile evidence: `cmake --build --preset build-debug --target StringEncodingSmoke` exited `0` and produced
  `F:\AiluEngine\artifacts\out\test\bin\x64\debug\StringEncodingSmoke.exe`.
- T1.1 did not change conversion behavior or migrate any caller; implementation and error-path coverage remain in T1.2.
- T1.2 added `StringEncoding.cpp` with explicit-length Win32 conversion, strict invalid-sequence flags, `INT_MAX` guards,
  and transactional output replacement.
- T1.3 changed legacy `ToChar/ToWChar` wrappers to delegate to the new bounded APIs while preserving their old empty-result
  failure surface for source compatibility.
- T1.4/T1.5 expanded `Test/StringEncodingSmoke.cpp` with ENC-01..10 and kept all Asset/Path/Editor public migrations out of
  M1.
- Encoding smoke evidence: `F:\AiluEngine\artifacts\out\test\bin\x64\debug\StringEncodingSmoke.exe` exited `0`.
- Full build evidence: `cmake --build --preset build-debug` exited `0` and produced
  `F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe`.
- Known environment note: Git emits permission warnings for `C:\Users\BoomBac/.config/git/ignore`; no source/build failure was
  attributed to that warning.

## M2 execution record

- Historical checkpoint before T2.4–T2.6 completion; the final M2 status is recorded below.
- T2.1 added the named `PathUtils::IsLogicalAssetUri(StringView)` classifier and `PathEncodingSmoke` without changing
  `ResourceMgr::NormalizeAssetPath` or any AssetPath/SystemPath public alias.
- T2.1 evidence: `PathEncodingSmoke.exe` exited `0`; the test covers `engine://`, `editor://`, `project://`, case-sensitive
  scheme matching, malformed schemes, drive paths, UNC paths, and explicit native `Path` construction.
- Full M2 migration remains pending; no FileManager, watcher, or ResourceMgr public path migration has started.
- T2.2 added `PathUtils::TryPathFromUtf8` / `TryPathToUtf8`; `PathEncodingSmoke.exe` exited `0` for PATH-01/PATH-02
  conversion and rejection cases.
- T2.3 preserved UNC/device prefixes in `FormatFilePath`, added independent logical URI normalization, corrected bounded
  `GetFileName` handling, and added `Path` absolute-path classification; `PathEncodingSmoke.exe` exited `0` for PATH-04..10.

## M2 final status

- Status: `PASSED`; T2.1 through T2.6 completed in the working tree.
- T2.4 added native `Path` overloads to `FileManager`; legacy `WString` overloads remain adapters. UTF-8 `String`
  content is written as bytes through `std::ofstream` and Unicode filenames are exercised by the smoke fixture.
- T2.5 retained native `Path` storage in `FileWatchService`, added rename pairing while preserving the `WString`
  event ABI, and verified Dispatcher path/extension lookup with Unicode filenames.
- T2.6 evidence: `PathEncodingSmoke.exe` exited `0` for PATH-01..12 and
  `cmake --build --preset build-debug` exited `0`; Editor output is
  `F:\AiluEngine\artifacts\out\editor\bin\x64\debug\Editor.exe`.
- The initial FileManager wide-path write hang is resolved by the native `Path` implementation; no standalone Editor
  or interactive visual acceptance was required for this CPU/path boundary milestone.

### M2 validation checkpoint

| Date | Task | Exact command / exit | Test IDs result | Evidence | Next |
|---|---|---|---|---|---|
| 2026-10-23 | T2.4-T2.6 | `PathEncodingSmoke.exe` / 0; `cmake --build --preset build-debug` / 0 | PATH-01..12 PASS | `Test/PathEncodingSmoke.cpp`; `F:\AiluEngine\artifacts\out\test\bin\x64\debug\PathEncodingSmoke.exe` | M3 T3.1 |

## Resume Protocol

每次继续：`AGENTS.md → README.md → progress.md → 当前 mX-*.md → 相关源码`。用 `Current Task` 接续；只运行该任务和本阶段需要的验证；每次验证立即更新本文件。必须完成当前阶段的全部 Acceptance 后才能推进。

## M3 T3.1 checkpoint — 2026-10-23

- Status: `PASSED` at the legacy-project replay prerequisite; no M3 representation migration has started.
- Added `Test/AssetPathSmoke.cpp` and its CMake target. Actual ResourceMgr calls freeze three schemes,
  Unicode keys, relative/default-domain behavior, leading separators, repeated separators, dot segments,
  trailing separators, case-sensitive schemes, runtime keys and engine/editor/native mount resolution.
- `cmake --build --preset build-debug --target AssetPathSmoke`: exit 0.
- `F:/AiluEngine/artifacts/out/test/bin/x64/debug/AssetPathSmoke.exe`: exit 0, `0 failures`.
- `cmake --build --preset build-debug`: exit 0. Initial sandboxed configuration failed on source reads and
  F: output writes; the elevated retry passed. No source defect was inferred from that failure.
- Prerequisite gap: M0 `Fixtures/asset_document_baseline.json` is a synthetic encoding example with
  `cacheKey=m0-baseline-utf8-project-texture`, not an exported engine asset/cache record. The regression
  snapshot table above still records real GUID/URI, serialized assets and DDC keys as `NOT RUN`.
- AST-01..03: partial baseline coverage only; AST-04..14 migration acceptance: `NOT RUN`.
- Next: create an isolated replayable legacy project/assetdb/.alasset/scene/prefab sample using the
  pre-migration Engine; export actual GUID, URI, dependency, subasset, registry and DDC observations;
  repeat import/open/reload and compare before proceeding to T3.2. Do not enter M4.
- Existing M0–M2 dirty files were preserved. No Asset fields, aliases, reflected headers, generated code,
  persistence schema, production resource files or DDC contents changed.
## M3 baseline recovery — 2026-10-23

- T3.1 CPU replay baseline now exists in `Fixtures/replay-project`: real ProjectManager-generated Unicode
  project descriptor/settings, ScriptAssetHandler-generated .alasset, ResourceMgr-generated assetdb,
  source Lua file, actual ArtifactWriter/DDC bytes and observed GUID/URI/content/key/revision values.
- `AssetMigrationSmoke record <absolute Fixtures/replay-project>` and `replay <same root>` both exit 0.
  Two candidate loads/Publish calls preserve the handle and advance revision to 2; .alasset reserialization
  is byte-identical; process restart loads the old assetdb and hits the original DDC artifact exactly.
- Source hash: 13932247831423851000; actual artifact key hash: 9416325390373228621.
- Fixed a reproduced prerequisite defect: JsonArchive missing-file diagnostics called path.string(), which
  threw for emoji project paths. Diagnostics now use native wide paths; JSON schema is unchanged.
- `cmake --build --preset build-debug`: exit 0 after baseline recovery.
- Remaining coverage: Scene/Prefab, watcher, imported mesh/texture, embedded subassets and live Editor/Player
  require later M3 validation. Current fixture is Script/CPU coverage and does not claim those cases.
- T3.2 may proceed against the frozen key smoke and real CPU project baseline. M3 remains IN_PROGRESS.
### T3.2 implementation checkpoint

- Added named `ResourceMgr::TryNormalizeAssetUri(StringView, String&)` and
  `TryResolveAssetUri(StringView, Path&)`; legacy WString APIs remain unchanged.
- Strict UTF-8 and embedded NUL validation; reject native/unknown scheme inputs and traversal beyond
  the mount root; reject colon/ADS segments. Existing logical key spelling is preserved.
- `AssetPathSmoke` passes with invalid-input/Unicode/native resolution cases; real project replay passes
  with unchanged GUID/document bytes/source and artifact hashes. No alias/field/schema change yet.
- T3.2 full Debug build: exit 0; diff whitespace check passed for changed code/CMake. Next T3.3.

### T3.3 UTF-8 index implementation checkpoint

- `AssetPath=String`, `SystemPath=Path`; URI-to-GUID index and runtime resource pool store UTF-8 keys.
- Wide APIs remain compatibility entry points with strict bounded key encoding; invalid UTF-16/NUL
  raises invalid_argument before registry insertion. Raw runtime IDs retain their original spelling.
- Added direct UTF-8 GetAsset(StringView) and duplicate URI/GUID conflict diagnostics.
- Rename/Move now update indices without Unregister/recreate of the registry slot; tests assert unchanged
  handle/revision/dependencies. These APIs still leave disk moves to the existing Editor flow.
- AssetMigrationSmoke replay passes on a temporary copy with the original source timestamp restored;
  original observed GUID/source hash/artifact key/revision and exact document bytes are unchanged.
- Additional passing assertions: URI lookup, duplicate ownership rejection, subasset registration/removal,
  rename/move, native handler reload (one revision advance), runtime raw-key lookup/release, invalid-key rollback.
- Production Asset::_asset_path/_external_asset_path, mount fields, handler contexts and project fields
  are still wide compatibility surfaces. T3.3 native mount storage and T3.4 field migration remain pending;
  changing aliases is not evidence those fields have migrated. M3 is IN_PROGRESS, not PASSED.
### T3.3 final checkpoint — 2026-10-23

- Mount descriptors/domains now store String schemes and native SystemPath roots/database paths.
  Legacy static root getters/configuration APIs remain wide compatibility surfaces.
- Final commands: `cmake --build --preset build-debug --target AssetPathSmoke AssetMigrationSmoke` / 0;
  `AssetPathSmoke.exe` / 0; `AssetMigrationSmoke.exe replay <absolute Fixtures/replay-project>` / 0;
  `cmake --build --preset build-debug` / 0; `git diff --check` / 0 (line-ending warnings only).
- Debug Editor artifact: `F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe`.
- T3.3 index/pool/mount storage implementation is complete with retained wide API adapters. Watcher key
  boundaries remain wide/native (not logical URI) and require AST-11 runtime acceptance later in M3.
- Next task: T3.4. Asset::_asset_path is still logical WString; _addi_info is mesh/shader text;
  _external_asset_path is mixed source URI/native path in existing handlers and must not be blindly
  changed to a logical-only alias. No reflected source header/generated file has been changed.
- M3 remains IN_PROGRESS: Scene/Prefab, external asset field/caller migrations, actual imported artifact
  parity, watcher and Editor/Player lifecycle cases remain open. Do not enter M4.
- Validation report: `m3-validation-report.md`. Original M0-M2 dirty work preserved; temporary failed
  baseline attempts removed, canonical old project oracle retained. Initial test log truncation was
  identified, backed up and restored; subsequent test logs are isolated under the system temp directory.
## T3.4 Asset field migration — 2026-10-23

- Asset::_asset_path now stores UTF-8 AssetPath; _addi_info stores UTF-8 mesh/shader text. AssetPath alias
  moved to Asset.h. _external_asset_path remains wide: handlers use both source URI and native paths.
- Wide/UTF-8 constructors validate malformed sequences/NUL. AssetPathWide returns an owning, strictly
  converted compatibility value; GetAssetPath/GuidToAssetPath return stable UTF-8 references.
- Migrated required Editor, script, audio and handler consumers. UTF-8 UI/automation text reads bytes
  directly; still-wide Scene/Editor/load/context APIs use explicit owning conversions.
- Fixed a reproduced compatibility regression: exact registered legacy runtime keys must be looked up
  before strict normalization. Added a runtime://script Unicode key regression which first failed and
  now passes. Strict normalization itself retains its existing validation contract.
- AssetMigrationSmoke now asserts field types, Unicode constructor/copy/wide roundtrip and malformed
  UTF-8 rejection; old project/assetdb/document/source/DDC replay remains byte/key identical.
- Validation: AssetPathSmoke / 0; AssetMigrationSmoke replay / 0; BuildAssetGraphSmoke / 0;
  cmake --build --preset build-debug / 0. Evidence logs: Temp/m3-t34-debug-final.log,
  Temp/m3-t34-target-final.log and Temp/m3-regression-run/build-asset-graph.log.
- ScriptSmoke and ScriptRegression built, but both stop before test logic with the existing startup
  assertion ScriptSystem has not been initialized (exit -2147483645). No pass is claimed for them;
  their startup code calls ScriptSystem::Get without constructing/Init first. This is outside the
  Asset encoding change and is recorded for M3 acceptance rather than changed opportunistically.
- Asset is not reflected and its fields have no APROPERTY metadata. No generated file changed; project
  and document reflection headers/schema were preserved. Full Debug built Editor and Blender plugin.
- T3.4 implementation complete; next T3.5 cache/fingerprint compatibility audit and CPU artifact checks.
## T3.5 cache/fingerprint compatibility — 2026-10-23

- Audited AssetArtifactKey::Hash: only numeric source/import-setting/dependency/version fields; no
  UTF-16 AssetPath storage bytes are hashed. HashArtifactDependency already uses UTF-8 URI bytes plus
  file size/write time/content hash. CalculateSourceFingerprint still receives native wide paths.
- MakeFbxSourceCacheKey still explicitly encodes native path to UTF-8. Embedded material identity still
  uses owner GUID and GetImportedMaterialLocalId (String), including prior slot-based aliases.
- No importer/artifact version, GUID algorithm, .almesh durable source or production cache was changed.
- Existing recorded source hash 13932247831423851000 and artifact hash 9416325390373228621 remain exact.
- BlenderPersistenceSmoke / 0 (.almesh roundtrip/truncation and legacy tag defaults);
  BlenderMeshCacheSmoke / 0 (identity/collision/weak ownership/capacity); full Debug build / 0.
  Logs: Temp/m3-t35-artifact-build.log, Temp/m3-t35-debug.log and Temp/m3-regression-run/*.log.
- Actual texture/model import warm-cache parity still belongs to final AST-10 acceptance; these CPU
  checks do not claim GPU import execution. T3.5 audit complete, next T3.6 lifecycle/caller acceptance.
## T3.6 CPU lifecycle checkpoint — 2026-10-23

- Extended AssetMigrationSmoke replay with a valid PCM .wav source under Chinese/Japanese/emoji paths.
  Uses actual ImportResource/CreateAsset/SaveAsset/RenameAsset/MoveAsset/ReloadAsset/DeleteAsset/Tick.
  Disk document and sidecar moves are explicit test operations corresponding to the Editor's caller
  responsibility; the test is not a claim of interactive AssetBrowser acceptance.
- Import registers a UTF-8 URI. Rename/move retain GUID/handle. Reload advances revision once and its
  native source path resolves to an existing moved file. Delete removes URI and published object.
- The initial delete assertion incorrectly assumed IsValid immediately becomes false. Source review
  confirmed existing generational-slot semantics: Unregister clears Resolve, and slot reuse changes
  generation. The test now checks that actual contract; no AssetRegistry semantics were changed.
- AssetMigrationSmoke replay / 0 including original golden comparison and new audio lifecycle;
  full Debug / 0 before final style/search-text changes; final build result recorded below.
- Current task remains T3.6. Remaining: live AssetBrowser operations/Chinese project and Player startup,
  actual watcher change/delete/restore dispatch, Scene/Prefab legacy reopen and imported texture/model
  warm-cache parity. Original ScriptSmoke/ScriptRegression startup assertions also remain acceptance gaps.
- Do not mark M3 PASSED or enter M4. Field/code implementation and automated CPU evidence are separate
  from the remaining Editor/GPU/runtime acceptance work.
### Final checkpoint of this continuation

- T3.4 implemented and T3.5 audited; current task T3.6, status IN_PROGRESS.
- Final AssetMigrationSmoke target build and replay exit 0; final full build-debug exit 0, including
  Editor and Blender plugin. Final git diff --check exits 0 (line-ending warnings only).
- Rechecked generated files and FileAppender_log.txt: no new dirty entries. Test logs and destructive
  lifecycle file operations are isolated to Temp or disposable replay copies; the frozen oracle was
  not regenerated after migration. Existing M0-M3 working changes remain preserved.
- Updated architecture and m3-validation-report.md with UTF-8 field/return contracts, exact legacy-key
  compatibility, actual Unicode audio lifecycle coverage, script test startup failures and remaining
  live/Scene/Prefab/watcher/import acceptance gaps.
## Goal continuation: remaining M3 runtime acceptance — 2026-10-23

- Goal remains completing all M3 gates. Previous continuation classified as progress: fields, native
  path boundaries, tests and runtime evidence changed. No completion claim or M4 work.
- Repaired ScriptSystem's actual Unicode boundary: native Path IO + UTF-8 Lua source compilation,
  native-to-UTF8 cache/diagnostic keys, BOM/interpreter-line compatibility, safe standalone Tick.
  OnScriptFileChanged ignores RunFile path-only records rather than treating them as asset GUIDs.
- ScriptSmoke now constructs its ScriptSystem owner and passes. ScriptRegression owner setup and
  stale fixture APIs were updated (current time properties/log_info/Vec3 constructor/input method,
  rigid_body2d spelling and same-GUID prototype sharing). Its full run now reaches tests but still
  fails late facade assertions and crashes in Physics Callback Dispatch; not counted as passing.
  Logs: Temp/m3-regression-run/script-regression-fixed.log and FileAppender diagnostics. These
  independent harness/subsystem issues remain recorded; do not report the full suite green.
- AssetMigrationSmoke / 0 now covers real CJK/emoji Lua RunFile (BOM + shebang), GUID-bound prototype
  execution and FileWatchService -> FileChangeDispatcher -> ResourceReloadService -> ScriptSystem
  modification/delete/restore. Reload callback counts are 1/unchanged/2, preserving last good code.
- Added Fixtures/legacy-scene.almap: unchanged HEAD Engine/Res/WaterTest/empty_scene.almap bytes,
  SHA256 C227CE4852853CAFB86BB3D42165419A5727F5030C98CD0922823DE13A33C8DB.
  Added legacy-prefab.alprefab: explicit v1 schema oracle derived from the unchanged pre-migration
  schema (not claimed to be a pre-migration serializer recording). CPU handler instantiation and
  its script GUID reference lookup pass; Scene document persistent GUID roundtrip passes.
- Real Editor CPU startup of Temp/m3-runtime-acceptance/中文工程_日本_😀 passes Cpu.* 4/4.
  Evidence: Temp/m3-runtime-acceptance/cpu-report.json; all 4 statuses passed, no GPU/swapchain created.
- Task-owned hidden live Editor PID 51664 opened old Scene GUID 6abca545-d271-4c76-b214-913472735574
  (19 entities) and returned correct Chinese Script/Prefab URIs via read-only automation.
  Evidence: Temp/m3-runtime-acceptance/live-queries.json and .ailu/editor_session.json in that project.
- PrintWindow transport succeeded but image is all black; NOT visual acceptance. Artifact:
  F:/AiluEngine/artifacts/out/editor/bin/x64/debug/M3EncodingAcceptance/editor-client.png.
  Need another capture route to prove actual AssetBrowser labels. The render validation skill's
  evidence/cleanup rules were applied; capture transport is not a visual pass.
- PID 51664 was terminated by verified executable path to avoid normal Editor config writes/capture
  cleanup. No task-owned Editor remains. Editor/EngineConfig.json and Editor/EditorConfig.json hashes
  match pre-run values (editor-config-before.json / editor-config-after.json in runtime acceptance dir).
- Final current build-debug / 0 (Temp/m3-goal-debug.log), AssetImportQueueSmoke / 0, ScriptSmoke / 0,
  git diff --check / 0. Pending source tests can be rebuilt with the same required Debug preset.
- Next concrete work: GPU-visible AssetBrowser evidence via a hidden-window-compatible capture route;
  actual texture/model import cold/warm artifact equality and complete GUID inventory comparison;
  current-source Player build/startup from an isolated package. A stale Player.exe already exists,
  but Debug CMake currently has AILU_BUILD_PLAYER=OFF; do not treat that stale binary as current proof.
  Keep fixed F:/AiluEngine build/artifact roots and restore any temporary CMake cache option change.
## Unicode Player runtime continuation - 2026-10-24

- T3.6 / M3 remains IN_PROGRESS; no M4 milestone started.
- Repaired native Shader metadata file input (Path), locale-dependent FileAppender output (strict
  UTF-8 bytes in binary ofstream), and observed PNG Unicode file opens (_wfopen_s + stbi_load_from_file).
  Internal LogMessage remains wide; invalid UTF-16 writes a stable ASCII rejection record.
- Full Debug builds exit 0: Temp/m3-log-utf8-build.log and Temp/m3-png-native-build.log.
  LogSmoke Unicode/continued-output regression exits 0: Temp/m3-regression-run/log-utf8-smoke.log.
- Player PID 32104 loaded the Unicode startup scene, received one WM_CLOSE and exited 0 in 42.27s.
  Evidence: Temp/m3-runtime-acceptance/player-before-png-result.json and player-before-png-fix.log.
  That run also had Unicode PNG open errors, so it is NOT complete asset acceptance.
- After PNG repair, PID 23924 had no PNG open errors, but did not reach startup scene success or exit
  within 180s. This is FAIL, not a visual/startup pass. Evidence: player-result.json and package
  FileAppender_log.txt under Temp/m3-runtime-acceptance. Verified owned path before forced termination;
  no owned Player remains. Runtime initialization/close wait needs further diagnosis.
- Attempted direct CPU PNG probe could not link internal parser/CubeMap symbols; removed that probe
  and its target addition without extending DLL exports. Existing AssetMigrationSmoke rebuild and
  frozen replay exit 0 (Temp/m3-final-replay-build.log, Temp/m3-final-replay.log).
- Restored original Player user-data file inventory exactly: 1887 files match, 564 test-created files
  individually removed (player-userdata-restored.json). Debug AILU_BUILD_PLAYER remains OFF.
- Remaining gates: actual Browser text/image acceptance; model/texture cold/warm identity and full
  inventory comparison; Player startup/close with real Unicode textures. Previously recorded full
  ScriptRegression facade/physics failures remain unresolved. M3 is not marked PASSED.

## 2026-10-24 final gate audit (authoritative current checkpoint)

T3.1-T3.6 implementation is present; T3.7 acceptance is BLOCKED by reproduced failures. This is not
M3 completion. M4/M5 have not been started. Earlier checkpoint statements of missing startup success
were corrected by inspecting the fully flushed log: the post-PNG-fix Player DID load its startup scene.

### New code and reproducible checks

- Test/AssetImportEncodingSmoke.cpp: actual WIC PNG and FBX SDK imports under CJK/emoji native paths;
  native database inventory; strict same-key cold miss/store/warm byte equality; altered-setting miss;
  texture/mesh artifact deserialize; repeated-import and nonempty embedded-material identity checks.
  Command: cmake --build --preset build-debug --target AssetImportEncodingSmoke, then executable with
  absolute repository root and a NEW absolute output directory (existing output is refused).
- Complete source-DB versus runtime inventory: 125/125 GUID, URI, type and native path entries equal.
  All 125 HEAD document contents equal (only checkout CRLF is normalized by the comparator); no missing
  documents. Source/dependency fields and per-document hashes are recorded. No live asset data rewritten.
  Evidence: Temp/m3-import-encoding-evidence/inventory-comparison.json; reproducible comparator
  Temp/m3_compare_inventory.py m3-import-encoding-evidence. Frozen old project remains separately replayed.
- Texture key=14963649337038106810, source=48409500649021647, artifact=49409 bytes. Original and repeated
  Unicode PNG imports equal. Material-bearing mesh key=7603221660645027499, source=8862735324822741249,
  first artifact=5658 bytes. Both first-import artifacts survive exact DDC warm load and deserialize;
  this is NOT the same as repeated native FBX import equality.
- Final six related smoke results all exit 0: LogSmoke, ScriptSmoke, AssetPathSmoke,
  AssetImportQueueSmoke, BuildAssetGraphSmoke, AssetMigrationSmoke (frozen replay).
  Evidence: Temp/m3-regression-run/final-results.json and corresponding *-final.log files.
- Full required Debug build exit 0: Temp/m3-final-debug-20261024.log. Final import test target build
  exit 0: Temp/m3-import-final-build4.log. git diff --check exit 0: Temp/m3-final-diff-check.log.
- Added render.capture_window via existing ImageCaptureService. RenderPipeline owns only its pending
  session ID; atomic handoff avoids losing a new request during previous-session completion. Capture
  runs after UI composition in the same command buffer and restores render-target state. Capture status
  uses native paths and recursively lists files in service-created session directories.
- Added editor.activate_panel using existing DockManager::ActivateDock and existing reflected type names;
  no new reflected class, global service, generated file, or scene mutation. External capture writes
  use existing automation permissions; panel activation is a safe write.
- Player now waits for GPU after stopping render submission and BEFORE deleting its owned pipeline.
  This repairs an observed lifetime-order defect, but does not by itself fix the remaining GPU stall.

### Reproduced failures (do not report PASS)

1. AST-09/10 repeated material-bearing native FBX import: local IDs change source:40 -> source:84 ->
   source:128 for identical source bytes and settings. The same-parent ASCII/Unicode filenames are used
   so dependency base-directory relocation cannot explain the difference. GetImportedMaterialLocalId
   consumes FbxParser's material GetUniqueID; this is SDK object identity rather than a stable source ID.
   FbxParser/TextureImporter/Physics2DWorld are unchanged by this migration. The original cube had no
   materials; the stronger nonempty-material assertion correctly rejected that vacuous fixture.
   AssetImportEncodingSmoke exits 1 on the retained identity assertion. Evidence:
   Temp/m3-import-encoding-evidence/{material-imports.tsv,mesh-0.artifact,mesh-1.artifact,mesh-2.artifact,
   imports.tsv,subassets.tsv}; Temp/m3-import-encoding-evidence.log. Fixing persistent importer identity
   needs an explicit compatibility/version decision; do not silently change existing GUID derivation.
2. AST-13 Browser: actual GPU readback completes and image is nonblack. Existing AssetBrowser panel
   shows the two project assets, but CJK names render as '?' glyphs. Read-model URIs are correct UTF-8.
   Font::GetChar(char), Map<char,FontChar> and current font atlas form the separate text-layout/glyph
   limitation (M5 boundary). No fake visual PASS. Artifact beside actual Editor.exe:
   F:/AiluEngine/artifacts/out/editor/bin/x64/debug/M3BrowserEncoding20261024d/session_1/window_0000.png;
   responses.json in its parent records asset query, panel activation and capture completion.
3. AST-13 Player: current Unicode package loads the startup scene. A cold run PID 46596 exits 0 in
   156.82s; debugger proves the long initialization was DXC RayTraceGI library compilation. Warm runs
   can stall in D3DContext::WaitForGpu during Finalize. Restricting WM_CLOSE to AiluEngineClass and
   waiting before pipeline destruction did not eliminate the wait. Original old scene was also tested
   from the isolated project path; failed runs force-terminated after executable-path verification.
   Evidence: Temp/m3-runtime-acceptance/player-cold-result.json, player-main-stack.txt,
   player-warm-stacks.txt, player-shutdown-fixed-stack.txt, player-empty-scene-shutdown-fixed.log,
   player-legacy-scene-run.log and isolated package FileAppender_log.txt. Forced exit -1 is NOT a pass.
4. Full ScriptRegression now completes without access violation, 12/13 pass. Harness repairs include
   correct Animator fixture, float tolerances, reacquiring moved component references, explicit Scene
   script-bridge cleanup before PhysicsWorld destruction, and synchronized CPU fixture world positions.
   Remaining sensor integration failure is independent: Box2D types.h explicitly requires BOTH shapes
   to enable sensor events; Physics2DWorld.cpp sets enableSensorEvents only for sensors. Runtime physics
   was not changed. Evidence: Temp/m3-regression-run/script-regression-verified.log and script-crash-stack.txt.

### AST audit

| Cases | Current evidence / result |
|---|---|
| AST-01/02/03 | PASS data/path tests; Unicode PNG/FBX input opens; UI glyph acceptance tracked separately |
| AST-04 | PASS frozen Script replay plus complete 125-asset source/runtime inventory |
| AST-05 | PASS existing handle/revision/dependency assertions in AssetMigrationSmoke |
| AST-06/07 | PASS old assetdb/document/project, unchanged HEAD Scene and explicitly schema-derived v1 Prefab |
| AST-08 | PASS isolated audio create/import/save/disk rename/move/reload/delete; interactive full matrix not claimed |
| AST-09 | PARTIAL: registration, cache-restored owner/local IDs pass; forced native FBX import identity FAIL |
| AST-10 | PARTIAL: frozen old DDC, texture repeat import and mesh/texture warm hits pass; material FBX repeat FAIL |
| AST-11/12 | PASS actual watcher modify/delete/restore and strict UTF-8 document round trips |
| AST-13 | FAIL Browser glyph display and reliable Player GPU shutdown; capture transport and startup data pass |
| AST-14 | PASS Debug and six relevant smoke targets; optional full ScriptRegression still 12/13, separately recorded |

### Cleanup and next work

- All task-owned Editor/Player processes terminated; no other process was stopped.
- Player user-data restored byte-for-byte: 1887 original files, 564 task-created files removed individually;
  player-userdata-restored.json. No original file changed. Editor config hashes exactly match pre-run
  editor-config-before.json; a failed Editor launch's config write was restored using the recorded SHA.
- Debug cache AILU_BUILD_PLAYER restored OFF. Existing dirty work preserved; no commit/reset/clean.
- Next substantive work is resolving the documented stable FBX identity compatibility decision,
  codepoint-aware font/atlas prerequisites, and the GPU queue wait. Keep M3 BLOCKED; do not skip these
  gates or silently relabel them as complete. Source fixes crossing later milestone boundaries must
  stay explicitly scoped and keep persistent schema/key compatibility evidence.

## FBX diagnosis scope and result - 2026-10-24

User explicitly deferred Chinese display work. It is no longer a current M3 work item; retain earlier
screenshots as historical evidence. Current remaining gates are FBX material identity and Player GPU wait.
See m3-fbx-material-identity-investigation.md for the completed diagnosis: independent FBX record UID
2882010777792 versus SDK IDs 40/84/128, reproduced in two processes. Artifact bytes differ ONLY at the
serialized source ID fields, with identical key 7603221660645027499. No production code changed in this
investigation. Evidence: Temp/m3-fbx-identity-diagnosis/diagnosis.json. Repair requires persistent identity
and old-reference compatibility rather than renaming, slot IDs or cache deletion.

## Persistent embedded material identity implementation - 2026-10-24

This checkpoint supersedes the earlier diagnosis-only FBX identity failure. Chinese rendering remains outside the
requested scope. The independent Player GPU shutdown gate remains open; M3 is not marked complete.

- New embedded materials receive a persisted local GUID. Existing owner GUID and local IDs (including `source:40`)
  are retained by reconciliation; version-0 SDK IDs are never trusted as source UIDs.
- FBX material source metadata now comes from actual binary 7.x / ASCII Material records. Matching uses source UID,
  cached local ID, name plus node binding, unique name, then unique binding. Ambiguity rejects publication/save.
- Mesh documents add identity version, binding metadata and legacy slot aliases. Optional artifact section 20 carries
  identity metadata; old version-3 artifacts remain readable. Mesh importer version 4 invalidates previous DDC keys.
- Runtime registration, BuildGraph aliases, native load, save and typed cooking share this identity model.
- Deliberate version-1 limit: duplicate material names in the FBX source are rejected instead of guessing the association
  between file records and SDK objects. Duplicate source UIDs and malformed records are rejected as well.

Validation: `AssetImportEncodingSmoke` passes actual repeated FBX imports, Unicode source paths, literal legacy-document
migration, UUID document replay, parameter/rename/reorder/shared-material matching, transactional ambiguity rejection,
legacy artifact decoding, ASCII/64-bit binary UID decoding, and cold/warm/forced native FBX cooking with stable payloads.
Evidence: `Temp/m3-material-persistent-cook-final.log` and `Temp/m3-material-persistent-cook-final/`.
`BlenderPersistenceSmoke`, `BuildAssetGraphSmoke`, `CookPipelineSmoke`, `PackageBuilderSmoke` and frozen
`AssetMigrationSmoke` all exit 0; evidence: `Temp/m3-regression-run/material-identity-results.json`.
Full Debug build exits 0; evidence: `Temp/m3-material-persistent-final-debug.log`.
No interactive Editor visual acceptance was performed for this identity change.
Final verification after parser failure-guard review: AssetImportEncodingSmoke exits 0
(Temp/m3-material-persistent-verified.log); full build-debug exits 0
(Temp/m3-material-persistent-verified-debug.log). git diff --check passes; new identity files and
the import smoke satisfy the 120-column limit.


## Player shutdown diagnosis - 2026-10-24

Current-binary warm shutdown reproduces with PIX enabled. Same-package PIX-off tests exit 0 twice;
re-enabling PIX reproduces WaitForGpu again under a matched 15-second post-startup runtime.
This narrows the trigger to the PIX-enabled path; its internal mechanism remains unresolved.
Direct state exit also exposes an independent WaitForRender completion-notification wait.
No production code changed. M3 remains BLOCKED; Chinese rendering remains deferred.
See m3-player-shutdown-investigation.md and Temp/m3-player-shutdown-diagnosis/ for exact evidence.
User cache restored: 1887 original files, zero hash mismatches, 978 task-created files removed.


## PIX shutdown cause isolated - 2026-10-24

Controlled tests isolate premature main HWND destruction with PIX GPU Capturer loaded:
capturer-only still stalls; markers-only exits 0; native deferred main WM_CLOSE destruction exits 0 twice;
restoring the original source and rebuilding reproduces the same WaitForGpu stall.
Fresh API completion 0x1457 remains below target 0x145c. PIX/driver private internal mechanism is unproven.
Temporary source changes were restored byte-for-byte; restored build-debug passes. User cache hashes restored.
M3 remains BLOCKED pending production lifecycle repair and retest. Details: m3-player-shutdown-investigation.md.


## Player PIX window-close repair accepted - 2026-10-24

Production WinWindow::WM_CLOSE now requests exit and retains the main HWND until graphics teardown.
Full build-debug exits 0. PIX-on cold, PIX-on warm, two consecutive close requests, and PIX-off baseline
all exit 0 after verified scene startup plus 15 seconds. Evidence: Temp/m3-pix-close-fix/*-result.json
and corresponding logs; implementation and exact case list: m3-player-shutdown-investigation.md.
Player normal-close blocker resolved; overall M3 remains IN_PROGRESS for final AST review / interactive
asset acceptance. Chinese rendering remains deferred. Direct RequestExit synchronization is a separate follow-up.
User cache restored: 1887 original hashes match, zero originals changed, 564 new files removed.

## M3 user acceptance — 2026-10-24

Status: **PASSED**, following the user's explicit instruction “M3标记通过”. This decision supersedes earlier
BLOCKED/IN_PROGRESS milestone states and accepts the current implementation with the following follow-ups.
It does not turn unexecuted checks into successful test results; historical results and unchecked original criteria
remain as an evidence record. No additional source changes or tests were performed for this status update.

Accepted evidence includes legacy replay and asset inventory, UTF-8/native-path and asset lifecycle smoke tests,
persistent FBX material identity and cold/warm/forced cooking tests, PIX-on cold/warm/repeated normal-close and
PIX-off runtime exit checks, and the full Debug build. Exact commands and evidence remain in the validation reports.

Deferred follow-ups (not blockers to this user-accepted M3):
- Editor FBX reimport -> save scene -> close/reopen material-reference acceptance.
- Full AssetBrowser interactive import/save/rename/move/reload/delete matrix beyond existing smoke coverage.
- Consolidated AST-01..14 evidence/diff/compatibility review and remaining-boundary documentation cleanup.
- Chinese glyph rendering remains outside the current scope, as previously requested.
- Direct RequestExit completion-notification synchronization remains an independent runtime follow-up.

Next milestone: M4 / T4.1, still TODO; no M4 implementation was started by this acceptance update.

## M4 T4.1 checkpoint — 2026-10-24

- `D3DShaderCompileDesc::_filename` now stores native `Path`; DXC `LoadFile`, FXC `D3DCompileFromFile`, include roots
  and ShaderCook pass native paths at the backend boundary.
- Existing wide filename wrappers remain, while entry point, target and `D3D_SHADER_MACRO` remain narrow compiler tokens.
- `cmake --build --preset build-debug --target Editor` exited 0 and compiled ShaderCook, D3DShaderCompiler, D3DShader and
  D3DRayTracingShader. No shader algorithm or artifact format changed.

## M4 T4.2 checkpoint — 2026-10-24

- `NormalizeShaderDependencyPath(const Path&)` is now the native-path implementation; the existing `WString` API is an
  explicit adapter. Windows case folding remains `towlower` on native wide characters; no UTF-8 byte-wise lowercasing was added.
- `ShaderDependencyPathSmoke` writes Unicode shader/include files through native `Path`, verifies equal Path/wide keys,
  fingerprints/content hashes, and registry invalidation for both root and include files.
- `cmake --build --preset build-debug --target ShaderDependencyPathSmoke` exited 0 and the executable exited 0.
- The full M4 acceptance and full Debug build remain pending; T4.3 is the current task.

## D401 — DXC/FXC filename boundary (2026-10-24)

The compiler descriptor uses native `Path` for filesystem identity. Conversion to UTF-16 occurs through `Path::c_str()`
at DXC/FXC APIs; the legacy wide wrapper constructs the same native Path. Entry point, target and macro names remain
narrow because they are compiler tokens rather than filesystem paths.

## D402 — Shader dependency key boundary (2026-10-24)

Shader dependency keys remain the existing normalized wide representation for compatibility with Shader, artifact and
watcher consumers. Their canonical implementation now starts from native `Path`; the wide overload is only an adapter.
Windows case folding remains character-wise `towlower`, avoiding an invalid UTF-8 byte-wise equivalent. `ShaderDependencyPathSmoke`
confirms a Unicode native path and its legacy wide form map to the same key and reload registry entry.

## M4 T4.3 checkpoint - 2026-10-24

- glTF external dependency URIs are parsed as UTF-8, converted strictly with `TryPathFromUtf8`, resolved from the native
  glTF parent directory, and rejected when they are absolute or escape the import root through `..`.
- `GltfPathSmoke` passed with Unicode glTF and buffer names, exact binary byte comparison, URI preservation, and traversal
  rejection. The smoke intentionally tests the resolver directly; full parser execution still requires initialized runtime
  graphics state.

## M4 T4.4 checkpoint - 2026-10-24

- BlenderLiveLink keeps generated asset paths as UTF-8 logical URIs and converts Blender JSON filesystem paths explicitly to
  native `Path`. Cache keys no longer lowercase UTF-8 bytes; texture/world file operations use native paths before the
  compatibility ResourceMgr wide API boundary.
- `AiluBlenderLiveLink`, `BlenderMeshCacheSmoke`, `BlenderPersistenceSmoke`, and `AssetImportEncodingSmoke` passed. Plugin
  manifest smoke remains environment-blocked by write access to the existing `F:\AiluEngine\artifacts` output directory.
- ScriptSystem already uses explicit UTF-8/native-path conversion and native file reads from the M3 migration; no additional
  code change was required in T4.4.

## M4 T4.5/T4.6 checkpoint - 2026-10-24

- DX12 resource/debug names, DXC/FXC source paths, RenderDoc loading, thread descriptions, and plugin DLL loading use wide
  native APIs at their Win32 boundaries. The two fixed crash-log `CreateFileA` calls were changed to `CreateFileW`.
- Full `cmake --build --preset build-debug` passed and produced the Debug Editor executable. `ShaderDependencyPathSmoke`,
  `GltfPathSmoke`, `AssetImportEncodingSmoke`, `BlenderMeshCacheSmoke`, and `BlenderPersistenceSmoke` passed.
- `ShaderCookSmoke` exited 1 before PASS; this leaves IMP-01..02 runtime shader compilation unaccepted despite the Editor and
  shader compiler targets compiling successfully. The failure must be diagnosed before marking M4 `PASSED`.

## D403 - glTF URI boundary (2026-10-24)

glTF JSON URI fields remain UTF-8 logical data until strict conversion at the native filesystem boundary. Resolution is rooted
at the glTF parent directory and rejects absolute paths and normalized relative paths containing `..`.

## D404 - BlenderLiveLink path/cache boundary (2026-10-24)

Blender protocol paths are UTF-8; generated `project://` asset identifiers are logical UTF-8 URIs. Native texture/world file
operations use `Path`, and ResourceMgr compatibility calls receive explicit wide conversions only at their existing API boundary.

## D405 - Win32 path audit (2026-10-24)

Native filesystem and DX12 debug-name boundaries use wide APIs. Fixed ASCII filenames are also passed through wide Win32 entry
points so the audit does not retain an avoidable narrow path call.
points so the audit does not retain an avoidable narrow path call.

## Current M4 task checkpoint (authoritative)

- Current task: T4.6 acceptance and regression gate.
- T4.3, T4.4, and T4.5 implementation checkpoints are complete.
- Encoding-migration scope is `RELEASED_WITH_EXCEPTION`: the `ShaderCookSmoke.exe` failure is classified as an independent
  ShaderCook/strict-package path issue, not a String/WString migration regression. The native-path/import/Blender smokes and
  full Debug compilation remain green.
- M4 remains `IN_PROGRESS`; `ShaderCookSmoke.exe` and IMP-01..02 are not marked `PASSED`. Follow-up is required for the
  non-encoding `ResolveRelPath` optional-file handling and source-free strict-package metadata mapping.

## T4.6 encoding-scope waiver - 2026-10-24

- Disposition: `RELEASED_WITH_EXCEPTION` for the String/WString migration gate.
- Evidence: the failing path reaches `BuildShaderArtifactKey`/DXC setup, native source loading and DXC compilation succeed when
  the optional `ShaderInterop.h` probe is made non-throwing, and the remaining failure is `PACKAGE_SHADER_METADATA_MISSING`
  for a source-free strict package lookup.
- Non-goal of this waiver: it does not claim `ShaderCookSmoke`, IMP-01, IMP-02, or the complete M4 milestone passed.

## M5 T5.1/T5.2 checkpoint - 2026-10-24

- T5.1 audit confirmed the existing log data flow: `LogMessage` and `EditorLogRecord` stored message text as UTF-16,
  `ToString`/`ToDetailString` returned wide strings, OutputWindow converted messages back to UTF-8, and FileAppender
  converted the formatted wide detail string at the file boundary.
- `LogMessage::_message`, `LogMessage::ToString`, `LogMessage::ToDetailString`, and `EditorLogRecord::_message` now use
  UTF-8 `String`. The existing wide constructor and wide logging macros remain compatible through one explicit
  `WideToUtf8` conversion; invalid UTF-16 produces a diagnostic log message rather than silently passing through.
- Console and debugger appenders convert UTF-8 to UTF-16 only at their native output boundaries. FileAppender writes the
  formatted UTF-8 bytes directly. OutputWindow filtering, table display, details, and copy paths no longer reconvert the
  message. Pending/history byte accounting now measures UTF-8 bytes.
- `LogSmoke` and `EditorLogServiceSmoke` both exited 0 when run from the writable checkout directory. A first run from
  the external `F:\AiluEngine\artifacts` output directory failed because `FileAppender_log.txt` could not be created;
  this was isolated as an output-directory permission issue and is not a code result.
- `cmake --build --preset build-debug` exited 0 after the migration and compiled Engine, Editor, and generated code.
- T5.3-T5.6 implementation is now complete; T5.7 acceptance and final review remain TODO. M5 is still `IN_PROGRESS`.

## M5 T5.3-T5.6 implementation checkpoint - 2026-10-24

- T5.3 OutputWindow now keeps/filter/displays/copies log messages as UTF-8 without message reconversion. Console and
  debugger output retain explicit UTF-16 conversion only at the native output boundary.
- T5.4 public Window title storage and accessors now use UTF-8 `String`; `SetTitleW/GetTitleW`, `WindowProps(WString)`,
  and `WindowFactory::Create(WString)` preserve the compatibility boundary. Win32 creation and title updates use the
  explicit `*W` APIs.
- T5.5 adds a separate `TextInputEvent` and routes committed text from `WM_CHAR`, `WM_UNICHAR`, and IME committed
  result strings (`WM_IME_COMPOSITION/GCS_RESULTSTR`) to the focused UI element. Surrogate pairs are combined before
  conversion; no preedit/composition UI is claimed by this checkpoint.
- T5.6 InputBlock editing now treats cursor, selection, deletion, left/right movement, mouse mapping, and caret table
  positions as UTF-8 codepoint boundaries. The existing key fallback uses the complete converted text instead of taking
  only the first byte.
- Added `Test/UnicodeTextSmoke.cpp` and the `UnicodeTextSmoke` target. It passed with CJK/emoji round trips,
  `TextInputEvent`, WindowProps adapters, and invalid UTF-16 rejection.
- `UnicodeTextSmoke`, `LogSmoke`, and `EditorLogServiceSmoke` all exited 0 from the writable checkout directory.
  `cmake --build --preset build-debug` exited 0 after the event/UI migration.
- Remaining T5.7: GUI/IME runtime acceptance, title/clipboard live acceptance, and any final source-level ABI/diff
  review. M5 remains `IN_PROGRESS`; this checkpoint does not claim full M5 `PASSED`.

## M5 user acceptance - 2026-10-24

- Status: `PASSED` by explicit user acceptance.
- This acceptance does not convert the previously unexecuted GUI/IME/title/clipboard checks into execution evidence;
  those remain documented follow-ups rather than claimed runtime PASS results.
- M6 is now authorized to start with T6.1 residual static audit and regression closure review.

## M6 T6.1 start - 2026-10-24

- Current task: T6.1 re-run of the M0 static audit and residual conversion classification.
- No business-code change is authorized by this checkpoint until the current call sites are classified by semantic boundary.

## M6 T6.1 result - 2026-10-24

- The M0 search scope was re-run with read access to the previously ACL-protected source files. Current matching-line counts
  are `7002` for `String|WString|std::string|std::wstring`, `379` for `ToWChar|ToChar`, `134` for filesystem-path
  patterns, and `5` for `CreateFileA|CreateFileW`. The M0 baseline was `6513`, `392`, `136`, and `5` respectively;
  the combined string count is not a semantic regression metric because M4/M5 added source and smoke coverage, while the
  conversion and filesystem-pattern counts decreased.
- The residual `WString` scan contains `1241` matching lines (`Engine` 931, `Editor` 210, `Test` 85, `Player` 14,
  `Plugins` 1). These are classified by call-site family as follows; no high-risk inventory row remains `unclassified`:
  - `WIN32_UTF16`: Win32 `*W`, DXC, COM/process/window/debugger and native console boundaries. The wide value is required
    by the external API and is kept at the boundary.
  - `NATIVE_PATH`: `Path`, `FileManager`, `FileWatcher`, project/build/automation path adapters, import/reload paths, and
    native filesystem formatting. These are system paths, not logical asset identifiers; the remaining wide signatures are
    compatibility adapters or callers of existing native-path APIs.
  - `LOGICAL_URI`: `ResourceMgr` asset-path aliases/keys, asset metadata and Editor AssetBrowser/resource lookup paths.
    These remain compatibility surfaces because changing equality, persisted keys, or old asset loading is outside this
    closure task; the migration follow-up is recorded rather than silently reclassified as text.
  - `UTF8_TEXT_COMPAT`: serializer/log/UI compatibility constructors and explicit conversion helpers. Internal text is UTF-8;
    wide values only occur where the compatibility API or native sink requires them.
  - `THIRD_PARTY_OR_EXTERNAL`: importer/SDK values whose encoding is determined by the external API contract, including the
    existing FBX/other parser boundaries. They remain separately tracked and are not inferred to be UTF-8.
  - `TEST_COMPATIBILITY`: smoke and acceptance tests that intentionally exercise the retained WString adapters. The only
    round-trip `ToChar(ToWChar(...))` hit is `Test/StringEncodingSmoke.cpp:127` and is an explicit compatibility assertion,
    not an accidental production conversion.
- No `ToWChar(ToChar(...))`, `GetCharFromKeyCode(...)[0]`, or `ToChar(...)[0]` production hit remains in the audited scope.
- T6.1 status: `PASSED`; no production-code edit was necessary. Next task: T6.2 full-chain fixture regression.

## M6 T6.2 regression checkpoint - 2026-10-24

- Passed from the writable checkout with isolated output: `StringEncodingSmoke`, `PathEncodingSmoke`, `AssetPathSmoke`,
  `AssetImportEncodingSmoke`, `ShaderDependencyPathSmoke`, `GltfPathSmoke`, `LogSmoke`, `EditorLogServiceSmoke`,
  `UnicodeTextSmoke`, `BlenderMeshCacheSmoke`, `BlenderPersistenceSmoke`, `ScriptSmoke`, `AssetImportQueueSmoke`,
  `BuildAssetGraphSmoke`, `CookPipelineSmoke`, `PackageBuilderSmoke`, `PlayerBootstrapSmoke`, `DynamicLibrarySmoke`,
  and `ProcessPipeSmoke` all exited `0`. The frozen `Fixtures/replay-project` `AssetMigrationSmoke` replay also exited `0`.
- `PluginManifestSmoke` first failed because its self-generated fixture is placed beside the executable under the external
  `F:\AiluEngine\artifacts` tree, where directory creation is denied. The same binary and plugin set staged under a real
  writable temporary directory passed the complete scan/validation/duplicate/autoload/ID-load/runtime-gate suite.
- `PluginManagerSmoke` exposed a real nested-log reentrancy defect: the Tick observer attempted a rejected lifecycle mutation,
  `CanMutate` logged while `LogMsgImpl` held the output mutex, and the rejected flags were never assigned. `LogMsgImpl` now
  has a thread-local dispatch guard that drops recursive appender dispatch; the smoke then passed. The M5-compatible test
  observation vector was also corrected from `WString` to UTF-8 `String`.
- `DynamicLibrarySmoke` initially failed to link because `ConsoleAppender` was not exported from the Engine DLL. The public
  class is now marked `AILU_API`; targeted rebuild and runtime smoke passed.
- `ScriptRegression` was rebuilt from current sources and failed deterministically twice at the unrelated Box2D integration
  assertions `IntC/IntD on_trigger_enter` (12/13). This remains an independent regression, not an encoding result, and is
  not silently waived.
- Blender executable/installed runtime was not found on this machine, so Blender Live Link native/visual acceptance is
  `SKIPPED`/`INCONCLUSIVE` per the validation skill; no GUI or GPU PASS is claimed.
- `ShaderCookSmoke` remains the previously recorded non-encoding `PACKAGE_SHADER_METADATA_MISSING` exception. T6.2 remains
  `IN_PROGRESS` because the ScriptRegression and Blender prerequisites are unresolved; T6.3 is not opened as an acceptance
  gate yet.

## M6 T6.2 final checkpoint for current run - 2026-10-25

- After the reentrant log-dispatch guard and `ConsoleAppender` export fix, the full `cmake --build --preset build-debug`
  completed with exit `0`, including Engine, generated reflection code, BlenderLiveLink, and Editor.
- Freshly rebuilt `PluginManifestSmoke` passed in a real writable temporary staging directory. The same test still cannot use
  the external `F:\AiluEngine\artifacts` executable directory because that directory denies fixture creation; this remains an
  environment limitation, not a production scan failure.
- `PluginManagerSmoke`, `LogSmoke`, `EditorLogServiceSmoke`, `DynamicLibrarySmoke`, and `ProcessPipeSmoke` passed after the
  targeted fixes. Temporary diagnostic output was removed from the smoke sources.
- T6.2 remains `IN_PROGRESS`: current-source `ScriptRegression` still fails deterministically at the two Box2D sensor
  assertions (`IntC`/`IntD on_trigger_enter`), and no Blender executable is installed for native Live Link acceptance.

## M6 T6.2 Box2D sensor-event fix - 2026-10-25

- Root cause confirmed in `Engine/Src/Physics/2D/Physics2DWorld.cpp`: `enableSensorEvents` was enabled only for
  trigger shapes, while Box2D requires both the sensor and visitor shapes to enable sensor events. This prevented the
  ordinary collider `IntD` from being reported as a visitor for trigger `IntC`.
- The minimal fix sets `shape_def.enableSensorEvents = true` for every shape and preserves
  `shape_def.isSensor = shape._is_trigger`.
- `cmake --build --preset build-debug --target ScriptRegression` exited `0`; rebuilt `ScriptRegression.exe` passed
  `13/13`, including the real Box2D `IntC`/`IntD on_trigger_enter` integration assertions.
- `cmake --build --preset build-debug` exited `0`, including Engine, generated reflection code, BlenderLiveLink, and
  Editor. The Blender environment limitation, ShaderCook exception, and remaining GUI/visual acceptance gaps are
  unchanged.

## ShaderCook strict-package diagnosis refinement - 2026-10-25

- Temporary diagnostics confirmed that the current `ShaderCookSmoke` run does not reach strict-package metadata key
  construction or lookup. The first `CookPackageShaders` call fails while compiling `engine://Shaders/compute.hlsl`.
- The immediate error is `weakly_canonical: Access is denied` for the optional probe path
  `Source/Shaders/../ShaderInterop.h`; therefore the two metadata keys cannot be compared yet.
- Temporary key/error print instrumentation was removed after the run. The next fix/diagnostic target is optional
  `ShaderInterop.h` path probing in `PathUtils::ResolveRelPath`, followed by re-running the key comparison.

## M6 T6.3 compile/toolchain/regression checkpoint - 2026-10-25

- `cmake --build --preset build-debug` exited `0` twice. The generated reflection file inventory had the same aggregate
  SHA-256 before and after the second build (`21105537E919D9558814B8FE2B51F250819C74BAF7BE867A99267687DA2FA55F`).
- `cmake --build --preset build-debug --target ailu_test_targets` exited `0`, compiling the repository's registered test
  targets, including Editor/Player, plugin, Script, ShaderCook and encoding-related smoke targets.
- The T6.3 CPU/toolchain matrix passed with the real executable paths: `StringEncodingSmoke`, `PathEncodingSmoke`,
  `UnicodeTextSmoke`, `AssetPathSmoke`, `AssetImportEncodingSmoke` (with its required source-root/output arguments),
  `ShaderDependencyPathSmoke`, `GltfPathSmoke`, `AssetImportQueueSmoke`, `BuildAssetGraphSmoke`, `CookPipelineSmoke`,
  `PackageBuilderSmoke`, `LogSmoke`, `EditorLogServiceSmoke`, `DynamicLibrarySmoke`, `ProcessPipeSmoke`,
  `ScriptSmoke`, `ScriptRegression` (13/13), `PlayerBootstrapSmoke`, `BlenderMeshCacheSmoke`,
  `BlenderPersistenceSmoke`, `EditorProgressSmoke`, `EditorTaskServiceSmoke`, `ConsoleCommandRegistrySmoke`,
  `AutomationConsoleBridgeSmoke`, `PluginRegistrationSmoke`, and `BuildCliSmoke`.
- Frozen `AssetMigrationSmoke replay` passed. `PluginManagerSmoke` passed when staged in a writable workspace directory;
  its direct F: output run remains blocked by fixture copy ACL. `PluginManifestSmoke` remains unaccepted in this rerun
  because the current staged run did not reproduce its expected diagnostic counts; the earlier writable-temp result is
  retained as historical evidence, not replaced with a false PASS.
- `ShaderCookSmoke` remains failed before strict-package metadata lookup at the optional `ShaderInterop.h` probe with
  `weakly_canonical: Access is denied`. `UISliderHoverSmoke` was invoked without its dedicated GUI/runtime arguments and
  exited without output; it is `NOT RUN`, not a functional failure. Blender native/visual acceptance remains unavailable.
- T6.3 remains `IN_PROGRESS`; T6.4/T6.5 are not opened as complete acceptance milestones.

## M6 T6.3 strict-package and plugin-manifest follow-up - 2026-10-25

- The strict-package ShaderCook failure was fixed at its actual boundary. `ShaderArtifactCache` no longer asks the
  package metadata resolver to resolve a source file that is intentionally absent from a strict package; it constructs
  the safe `Data/Engine|Project/...` source identity directly, while metadata/artifact paths still use the strict resolver.
- `PathUtils::ResolveRelPath` now uses the error-code overload of `weakly_canonical` and falls back to lexical normalization
  for an optional missing path. Existing successful canonicalization is unchanged, while missing optional probes no longer
  abort the cook before metadata lookup.
- A fresh run of `ShaderCookSmoke` from `C:\Users\BoomBac\AppData\Local\Temp\AiluEngine_T63_ShaderRun2` passed with
  exit `0`, including cold/warm cook, include invalidation, strict package lookup, corrupt artifact rejection, and compile
  failure handling.
- `PluginManifestSmoke` exposed a second real staging issue: a missing library candidate could throw during canonicalization
  before duplicate-ID detection. `PluginManifest` now keeps a validated relative-but-not-yet-present library path lexical
  when canonicalization fails only because the file is absent; existing inaccessible paths are still rejected. The smoke
  passed from writable staging with the expected 8 invalid and 2 duplicate diagnostics.
- Final `cmake --build --preset build-debug` and `cmake --build --preset build-debug --target ailu_test_targets` both exited
  `0`. Generated reflection files remained reproducible; the prior repeated-build aggregate SHA-256 remained
  `21105537E919D9558814B8FE2B51F250819C74BAF7BE867A99267687DA2FA55F`.
- T6.3 CPU/toolchain evidence is now complete for the executable matrix, including `ScriptRegression` 13/13, Log and
  EditorLogService, AssetImportQueue, Editor/Player CPU smokes, ShaderCook, PluginManifest, and the frozen migration replay.
  GUI/visual acceptance (`UISliderHoverSmoke` with its dedicated runtime arguments) and Blender native/visual acceptance
  remain `NOT RUN`/`UNAVAILABLE`; they are not claimed as PASS. T6.3 remains `IN_PROGRESS` until those environment-backed
  acceptance cases are executed.

## M6 T6.3 GUI runtime follow-up - 2026-10-25

- `UISliderHoverSmoke` was invoked with its real two-argument CLI (`project.json`, `EngineConfig.json`) and exited `1` before
  the slider assertions. `FileAppender_log.txt` shows `Shader.cpp:40` failing to open a shader file; the current build embeds
  `AILU_SOURCE_ROOT=F:\\AiluEngine`, while the active source/resources are under `C:\\Users\\BoomBac\\OneDrive\\AiluEngine`.
- This is a checkout/CMake source-root relocation mismatch, not evidence of a slider regression. No source-root, asset, or user
  configuration was overwritten to force a PASS. GUI/runtime acceptance remains `BLOCKED` pending a build configured against the
  active checkout; Blender native/visual acceptance remains unavailable because no Blender executable is installed.
- A second final `cmake --build --preset build-debug` also exited `0`; no generated-code churn was observed. T6.3 therefore has
  complete compile/registered-test/CPU-smoke evidence, but remains `IN_PROGRESS` for the explicitly separated GUI and Blender
  environment gates.
