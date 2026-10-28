# AiluEngine Build Pipeline — Progress

> This file is the single source of execution status. Update after each implementation/validation session.

## Baseline

- Local commit: 50f49cc8fe0d6b128c23d86b602b3820274f4831.
- Baseline cmake --build --preset build-debug: exit code 0 before M0 edits.
- Existing dirty Editor/Engine/Asset/Test changes were preserved.
- Baseline Player package built after controlled external build-tree authorization.
- Baseline Player from a temporary cwd exited 1: Project::Load received an empty project path.

## Current Milestone

- M4 — CLI + Editor Build Profiles
- State: M4.1-M4.4 implementation is in place and CLI/Editor compile validation is passing. BuildWindow now exposes an editable output directory and a native folder picker, forwarding `--output` to the shared CLI. CLI smoke covers Unicode/space paths, reports and stable exit codes; live Editor interaction, Build & Run, dirty-state choice and cancellation acceptance remain open. The user authorized an out-of-order M5.2 package-facing increment: all 9 ResourceMgr built-in Mesh FBX sources are now replaced by Manifest-backed typed Mesh Artifacts, alongside the 2 graph Texture Artifacts and 4 graph Mesh Artifacts. The subsequently authorized M5.2 Shader increment is now scoped PASS: independent metadata, Manifest-indexed graphics/compute/DXR artifacts, strict source exclusion and missing-key/variant refusal are implemented and validated; see the M5.2 evidence section. Overall M5 acceptance remains open. The M1 no-DX12 device oracle remains explicitly deferred.
- Baseline: local commit 50f49cc8fe0d6b128c23d86b602b3820274f4831.
- Owner: Codex

## Progress

- [x] M0.1 local baseline + failing test
- [x] M0.2 explicit packaged runtime context and read-only in-memory Project
- [x] M0.3 resource roots, v1 config, path validation and cache separation
- [x] M0.4 independent runtime boot acceptance: startup scene loaded, real render loop ran, and graceful shutdown completed
- [x] M0 PASS recorded
- [x] M1.1 profile parsing, URI/GUID validation, and read-only AssetDB index
- [x] M1.2 typed Scene/Prefab/Material/Mesh/Sprite/Animation reference collection
- [x] M1.3 deterministic GUID closure and SpriteAtlas owner/sub-asset resolution
- [x] M1.4 graph/report output, stable diagnostics, and CPU-only smoke coverage
- [x] M1 resource/diagnostic matrix: 19-node typed fixture, dynamic warn/strict, build-input separation, profile/AssetDB/header error paths
- [x] M1 embedded mesh-material owner semantics
- [ ] M1 independent no-DX12 device oracle
- [x] M2.1 stage file plan
- [x] M2.2 manifest/runtime resolver
- [x] M2.3 staging/commit/rollback
- [x] M2.4 real movable package validation
- [x] M3.1 versioned CookKey, atomic BuildCache payload/meta, cache hit/miss report, and PackageBuilder integration
- [x] M3 runtime loader handoff for validated Texture/Mesh/Animation artifacts with explicit failure and no source fallback
- [x] M3.2 cold texture cooked payload generation and end-to-end package acceptance
- [x] M3.3 cold mesh/animation cooked payload generation and end-to-end package acceptance
- [x] M3.4 incremental package staging, source exclusion and full M3 acceptance
- [x] M4.1 shared BuildPipeline API, CLI subcommands, reports and structured events
- [x] M4.2 independent Editor BuildWindow and Build Profiles entry point
- [x] M4.3 direct TaskService launch, transcript event bridge and ProgressService state
- [x] M4.4 CLI smoke for Unicode/space paths, invalid profile and missing Player cases
- [x] Project descriptor extension migration: loader strictness, template/test/tool updates, and current external AiluTestProj renames
- [ ] M4 standalone C# AiluBuildUI launch/command acceptance (frontend implemented; runtime validation not run)
- [ ] M4 live Editor acceptance and GUI/CLI parity capture
- [x] M5.2 Shader metadata/artifact packaging and strict-runtime increment (2026-10-23; authorized out of order)
- [ ] M5 release validation

## Decision Log

| ID | Date | Decision / rationale |
|---|---|---|
| D-001 | 2026-10-21 | Windows x64 DX12 only; Loose Files first; no Pak/VFS in current scope. |
| D-002 | 2026-10-21 | Reuse GUID/AssetDB/DDC/registry; publish manifest as read-only index. |
| D-003 | 2026-10-21 | Build dependency closure is different from AssetDependency update semantics. |
| D-004 | 2026-10-21 | CLI and Editor use the same build implementation; Player knows nothing about BuildTool. |
| D-005 | 2026-10-21 | No milestone advancement before acceptance evidence. |
| D-006 | 2026-10-21 | Added explicit EApplicationRuntimeMode::kPackagedPlayer; Editor keeps default project-open behavior. |
| D-007 | 2026-10-21 | Packaged Player uses read-only Runtime Project, skips Editor mount/DDC/save, and redirects shader artifacts to user cache. |
| D-008 | 2026-10-21 | Package uses Data/Engine + Data/Project and a hand-built no-entity scene fixture; packaged runtime loads required engine primitives in memory. |
| D-009 | 2026-10-21 | Read-only packaged runtime still loads engine primitive Mesh resources in memory; it does not enable project writes or DDC. |
| D-010 | 2026-10-21 | M1 BuildAssetGraph lives in an Engine BuildPipeline layer and reads Project/AssetDB/documents directly; it does not initialize ResourceMgr, GraphicsContext or DX12. |
| D-011 | 2026-10-21 | SpriteAtlas and embedded mesh-material sub-assets are pre-indexed by owner GUID before closure traversal; both resolve to owner payloads rather than independent documents. |
| D-012 | 2026-10-21 | M1 CPU-only document access was extended to Sprite, animation, shader, audio and script fields; these paths do not call runtime handlers or ResourceMgr. |
| D-013 | 2026-10-21 | Embedded Mesh materials use owner-scoped stable local IDs (`source:<source_id>` or a deterministic value key); slot remains binding position, the document manifest stores material/texture inputs, and old slot GUIDs remain runtime aliases. |
| D-014 | 2026-10-21 | By explicit user authorization, M2 starts with the M1 no-DX12 device oracle deferred; this does not change the M1 acceptance record or claim M1 fully PASS. |
| D-015 | 2026-10-21 | M2 Manifest v1 is the packaged read-only index; packaged ResourceMgr projects it into memory and does not load Library/AssetDatabase.json. |
| D-016 | 2026-10-21 | Loose staging preserves logical project/engine paths, copies declared external inputs and an explicit shader support allowlist, and records content hashes with FNV-1a64 labels. |
| D-017 | 2026-10-21 | Commit uses same-volume sibling staging and a build-id-scoped previous directory; a failed stage rename attempts to restore the previous package. |
| D-018 | 2026-10-21 | User selected optional ImGui capability with Player default OFF. Player presets disable Editor/ImGui and isolate output under F:/AiluEngine/artifacts/player; Editor requires ImGui ON. Runtime UI clipboard is a platform service. |
| D-019 | 2026-10-21 | Real Player boot exposed eager ResourceMgr/native-UI/default-feature support inputs outside project closure. PackageBuilder explicitly stages their documents/sources, MSDF atlas and LUT/noise/weather inputs, with missing-file diagnostics; it does not add ImGui TTF to the default Player. |
| D-020 | 2026-10-21 | M3.1 keeps document compatibility as the explicit fallback when no validated typed DDC Artifact exists; CookCache never silently treats a missing or corrupt Artifact as a typed runtime payload. |
| D-021 | 2026-10-21 | CPU BuildPipeline extracts typed document fields with RapidJSON for stable CookKey inputs; it does not instantiate reflection documents. Cold texture cooking reuses the existing TextureImporter only after a validated source document/settings parse and COM initialization. |
| D-022 | 2026-10-21 | Cold texture cooking keeps COM initialized for the executing thread and releases it at thread exit; repeated DirectXTex imports in one BuildTool process must not initialize/uninitialize COM around each asset. |
| D-023 | 2026-10-21 | M3 cold Mesh cooking accepts durable `.almesh` Artifact source and rekeys it into the platform CookCache; AnimationClip cooking parses CPU JSON tracks/events/sprite frames/root-motion into the existing AnimationClipArtifact schema. |
| D-024 | 2026-10-21 | AiluBuild uses a wide-character direct CLI entry with `validate`, `collect`, `build` and `verify`; structured stdout uses `AILUBUILD_EVENT:` JSONL and the final event mirrors the exit code. |
| D-025 | 2026-10-21 | Editor BuildWindow launches AiluBuild through `EditorTaskService::StartTask` with direct executable/argument vectors; progress is reconstructed from transcript events and no DockWindow pointer crosses the task boundary. |
| D-026 | 2026-10-21 | Explicit package output is accepted only below the project Build directory; cancellation removes only the build-id-scoped staging directory and leaves the published package untouched. |
| D-027 | 2026-10-21 | BuildWindow keeps the shared CLI default output visible per profile, allows direct path editing, and uses a native folder picker; edited paths are forwarded as `--output` and remain subject to the shared Build-directory validation. |
| D-028 | 2026-10-21 | BuildWindow does not render a separate build log panel or create an additional log file; build diagnostics are emitted through the existing `LOG_ERROR` path. |
| D-029 | 2026-10-21 | Player artifact discovery is runtime data on `BuildRequest`; `AiluBuild` injects its configured artifact root and Engine no longer uses a compile-time artifact-root macro for Player validation. |
| D-030 | 2026-10-23 | User explicitly authorized completing M5.2 before M4 GUI acceptance. This does not advance the overall M4/M5 gate. Reuse ShaderArtifactCache and serializers; export portable Release-mode bytes plus independent metadata and a logical Manifest index, without a second cache or offline GPU PSOs. |
| D-031 | 2026-10-23 | Strict validation compares the complete metadata variant catalog against Manifest entries and checks Shader document source/type links before worker loading. Real failure injection showed that worker-loader exceptions alone can be swallowed; strict bootstrap must reject these packages first. |
| D-032 | 2026-10-28 | Project descriptors use only the `.ailuproject` filename extension; JSON remains the serialized content. Project loading rejects other extensions, and existing workspace/project fixtures and tools are migrated in the same change. |
| D-033 | 2026-10-28 | Debug Editor and Player share one CMake build tree and ImGui-enabled Engine target; Player output stays isolated. Release Player remains a separate runtime-only target because its Engine feature set differs. |

## Surprises & Discoveries

- 2026-10-21 Player ImGui repair: optional build capability with Player default OFF; dedicated Player presets disable
  Editor/ImGui and isolate output from Editor. Native UI clipboard calls moved to the platform layer. First no-ImGui
  boot passed the original assertion but exposed missing MSDF atlas and other eager ResourceMgr dependencies; an
  explicit runtime support allowlist and missing-font package regression now pass. Explicit Player window presentation
  was then repaired; final scene loading and close pass, with full scene visual acceptance still open. Evidence:
  `artifacts/m24/retest-no-imgui-*`.
- Application::Initialize ignored the existing _require_project field and unconditionally opened an empty project path.
- GetAiluRoot() would have overwritten Player roots with the compiled source root.
- Existing package HLSL compatibility requires staging Data/Inc/Render/ShaderInterop.h.
- Existing Player startup performs expensive runtime shader/texture initialization; read-only runtime keeps generated artifacts and project writes out of the package.
- Read-only ResourceMgr initialization skipped engine primitive Mesh globals; CubeMapGenPass then dereferenced an empty Mesh::s_cube on the first real frame.
- Player Tick is a continuous window loop; timeout without a close message is not a loading failure.
- Final Player evidence reached Application Initialize Success, loaded the startup scene, rendered in the continuous loop, and exited through the normal window-close path.
- M1 collector uses deterministic sorted nodes/references, stable FNV-1a graph hashes, and fixed diagnostic codes; reports are written as build-graph.json and dependency-report.json.
- Material, texture and SpriteAtlas scanning uses CPU-only document field extraction where full runtime document deserialization would cross into unrelated asset/runtime initialization; no ResourceMgr/GPU path is called.
- The expanded smoke fixture covers a 19-node closure across scene, mesh, material, texture, sprite/atlas, animation chain, prefab, audio, shader, skeleton, input, graph, widget, probe and script types.
- Embedded Mesh material identity was previously missing from the CPU graph because runtime registration used slot-index GUIDs. The document manifest now persists the owner-local identity and texture inputs; BuildGraph pre-indexes the derived owner sub-asset before traversal.
- Legacy Mesh documents with empty material slots but no embedded manifest are warning-compatible in Development and fatal under strict or Release policy; the runtime still registers the former slot GUID as a compatibility alias while making the stable owner-local GUID canonical.
- The Engine DLL imports d3d12.dll and dxgi.dll; proving no device creation independently would require a standalone BuildCore library or a device-creation interception boundary, which is outside a surgical M1 test change.
- M2 loose staging can derive project payloads from BuildGraph logical URIs and external inputs, but a real repository project/profile and a completed moved Player run are still required for M2.4.
- Runtime support is intentionally explicit in this milestone: Engine/Res/Shaders and Engine/Inc/Render/ShaderInterop.h are staged when present; the full Engine/Res tree is not copied by PackageBuilder.
- The sample Empty project references built-in Mesh/Material GUIDs from Engine/Res/assetdb.alasset, not the project AssetDatabase; the package overlay classified those nodes as engine-domain and staged their FBX/texture/shader sidecars.

## Validation

| Milestone | Command or procedure | Result / evidence |
|---|---|---|
| M0.1 | git rev-parse HEAD, git status --short, baseline Player run from temporary cwd | Baseline commit and dirty state recorded; old Player exit 1 with empty project-open error. |
| M0.2/M0.3 | cmake --build --preset build-debug | Exit code 0 after runtime context, ProjectManager, ResourceMgr, cache and preload-gate changes. AiluHeadTool reflection generation passed. |
| M0.3 | cmake --workflow --preset package-player-debug | Exit code 0; final package staged under F:/AiluEngine/artifacts/out/player/package/x64/debug. |
| M0.3 | Package JSON/AssetDB parse via PowerShell ConvertFrom-Json | Passed; v1 config uses Data/Engine, Data/Project, project://Scenes/minimal_scene.almap; minimal scene file is staged. |
| M0.4 CPU | cmake --build --preset build-debug --target PlayerBootstrapSmoke; run from temporary cwd | Build exit 0; smoke exit 0. Verified read-only Runtime Project, separated roots and save rejection. |
| M0.4 error | Temporarily set generated package engineRoot to ../outside, launch, restore config | Player exit code 1; config was restored. |
| M0.4 GPU/bootstrap | Launch absolute package EXE from temporary cwd; inspect FileAppender log and package/user cache | Reached read-only Runtime Project, package root, DX12 adapter and Application Initialize Success; PACKAGE_CACHE_EXISTS=False, user cache exists. |
| M0.4 final Player | cmake --workflow --preset package-player-debug; run final package, wait for Player startup scene loaded, then CloseMainWindow | Exit 0. Logs: Application Initialize Success, Player startup scene loaded, Exit, Exit RenderThread, FrameResourceManager shutdown, D3DContext Destroy, WinInputBackend shutdown, InputSystem destroyed. |
| M1 focused build | cmake --build --preset build-debug --target BuildAssetGraphSmoke AiluBuild -- /m:1 | Exit 0; Engine, AiluBuild and BuildAssetGraphSmoke compiled. |
| M1 CPU closure | F:/AiluEngine/artifacts/out/test/bin/x64/debug/BuildAssetGraphSmoke.exe | Exit 0; closure excludes unused asset, accepts GUID additional root, resolves SpriteAtlas sub-asset owner, emits reports, and detects missing GUID. |
| M1 expanded matrix | Same smoke executable | Exit 0; 19-node closure covers the planned CPU-only asset-type matrix, shared/deduplicated references, kBuild packageRequired=false, and Script warn/strict policy. |
| M1 error matrix | Same smoke executable | Exit 0; UNKNOWN_PROFILE, INVALID_URI, DUPLICATE_GUID, ASSET_DB_MISSING, HEADER_MISMATCH and MISSING_GUID/reference-chain cases passed. |
| M1 determinism/side effects | Same smoke executable | Three scans produced the same graph hash; scene/material/atlas source mtimes were unchanged. |
| M1 embedded material owner semantics | Same smoke executable | Exit 0; source-based local ID, owner-stable embedded GUID, slot binding, manifest texture build input, owner pre-indexing, legacy Development warning and strict error all passed. |
| M1 full build | cmake --build --preset build-debug -- /m:1 | Exit 0; Engine, BlenderLiveLink and Editor linked successfully. |
| M2.1-M2.3 CPU package smoke | F:/AiluEngine/artifacts/out/test/bin/x64/debug/PackageBuilderSmoke.exe | Exit 0; stage plan/Manifest v1, payload hash/path checks, no AssetDatabase payload, same-output previous package retention, and missing-scene failure preservation passed. |
| M2 Player compile | cmake --preset player-debug; cmake --build --preset build-player-debug -- /m:1 | Exit 0; manifest-aware Player and legacy package target compiled/linked. |
| M2 source hygiene | git diff --check | Passed; only pre-existing line-ending warnings remain. |
| M2 regression/full build | BuildAssetGraphSmoke.exe; PackageBuilderSmoke.exe; cmake --build --preset build-debug -- /m:1 | Both CPU smokes exit 0; default Engine, BlenderLiveLink and Editor build exit 0. |
| M2.4 package generation | AiluBuild with temporary overlay for `C:\Users\liusongchen_e\OneDrive\AiluTestProj\empty.json` | PASS; package `F:/GoogleDrive/AiluEngine/artifacts/m24/AiluTestProj-empty-package-003`, 9 closure assets, 239 staged files, Manifest v1 and no project AssetDatabase. Runtime launch/visual acceptance remains user-owned. |
| M2.4 optional ImGui repair | Dedicated Player Debug build; default build-debug; 3 CPU smokes; generated-project/export audit | PASS; Player OFF / Editor ON configurations compile, graph/package/bootstrap smokes exit 0, and Player excludes ImGui implementations. |
| M2.4 rebuilt real package | AiluBuild with current Engine/Res and original package-003 output | Stage PASS; 9 graph assets, 263 staged files, 0 diagnostics, previous package retained. Missing native font source is covered by smoke. |
| M2.4 actual boot/visual/close | Explicit Player window presentation, native UI scene base, applied DLL hash check, isolated cwd and System32-only PATH | Focused PASS: startup scene loaded, background presented, WM_CLOSE exit 0 with complete shutdown markers. Capture is partly occluded; full scene visual acceptance remains open. Evidence: artifacts/m24/retest-presentation-applied/. |
| M2.4 requested empty.json package regeneration | Release AiluBuild with temporary overlay derived from `C:/Users/BoomBac/OneDrive/AiluTestProj/empty.json`, current `Assets/scene/empty.almap`, and current `Library/AssetDatabase.json` | PASS: package `artifacts/m24/AiluTestProj-empty-package-006`, build id `m24-empty-006`, 10 manifest assets, 263 staged files, 0 diagnostics; all manifest payloads/runtime-support files exist, no project AssetDatabase or absolute source path. Player boot/move/visual acceptance remains open. |
| M2.4 user verification | User confirmation on 2026-10-21 | PASS: user confirmed M2.4 validation completed successfully. |
| M3.1 focused build | `cmake --build --preset build-debug --target CookPipelineSmoke -- /m:1` | PASS; Engine and CookPipelineSmoke compiled. |
| M3.1 CPU Cook smoke | `F:/AiluEngine/artifacts/out/test/bin/x64/debug/CookPipelineSmoke.exe` | PASS; cold rebuild, unchanged cache hit, changed-source new key/rebuild, atomic payload/meta and report path. |
| M3.1 PackageBuilder integration | `cmake --build --preset build-debug --target BuildAssetGraphSmoke PackageBuilderSmoke AiluBuild -- /m:1`; `PackageBuilderSmoke.exe` | PASS; existing graph/package regressions pass and PackageBuilder asserts first cook rebuild plus second cook hit. |
| M3.1 full Debug build | `cmake --build --preset build-debug -- /m:1` | Partial: Engine and Editor linked; pre-existing `AiluBlenderLiveLink.dll` `LNK1168` file-lock prevented overall exit 0. |
| M3 typed loader handoff | `cmake --build --preset build-debug --target CookPipelineSmoke PackageBuilderSmoke -- /m:1`; both smoke executables | PASS; Texture/Mesh/Animation handlers compile with manifest-provided artifact keys/paths and reject missing or invalid cooked payloads without source fallback; missing typed DDC reports `no_typed_artifact`; CPU smokes exit 0. |
| M3 graph regression | `cmake --build --preset build-debug --target BuildAssetGraphSmoke -- /m:1`; `BuildAssetGraphSmoke.exe` | PASS; CPU-only graph closure, diagnostics and deterministic report smoke exit 0 after CookPipeline JSON key extraction changes. |
| M3 cold texture cook retest | Corrected `CookPipelineSmoke` TGA fixture; `cmake --build --preset build-debug --target CookPipelineSmoke -- /m:1`; smoke executable | PASS: valid 2x2 RGBA TGA is cold-cooked through TextureImporter into a typed Artifact, repeated cold cooking is stable, import settings invalidate only the texture, and the unchanged mesh/animation records hit cache. |
| M3.3 cold mesh/animation cook | `cmake --build --preset build-debug --target CookPipelineSmoke -- /m:1`; `CookPipelineSmoke.exe` | PASS: durable `.almesh` is rekeyed into a Mesh Artifact; AnimationClip JSON preserves tracks, events and root-motion metadata; all typed payloads deserialize with the generated AssetArtifactKey. |
| M3.4 typed package/staging acceptance | `cmake --build --preset build-debug --target PackageBuilderSmoke -- /m:1`; `PackageBuilderSmoke.exe` | PASS: first package cold-cooks texture/mesh/animation plus compatibility scene, stages three cooked payloads, excludes texture source, retains `.almesh`, and second package reuses all four cache records. Rollback/missing-payload checks remain PASS. |
| M3 final CPU regression | `cmake --build --preset build-debug --target CookPipelineSmoke PackageBuilderSmoke BuildAssetGraphSmoke AiluBuild -- /m:1`; all three smokes | PASS; all focused targets compiled and all three executables exited 0. |
| M4.1 focused build | `cmake --build --preset build-debug --target AiluBuild -- /m:1` | PASS; BuildPipeline/PackageManifest and the new wide-character AiluBuild CLI compiled and linked. |
| M4.2 Editor build | `cmake --build --preset build-debug --target Editor -- /m:1` | PASS; reflection generated BuildWindow.gen.* and Editor linked with the independent Build Profiles window. |
| M4.3/M4.4 CLI smoke | `cmake --build --preset build-debug --target BuildCliSmoke -- /m:1`; `BuildCliSmoke.exe` | PASS; collect succeeds through a Unicode/space project path and creates graph/dependency/report files; invalid profile returns 2; missing `--no-build-player` binary returns 3. |
| M4 M1-M3 regression | `BuildAssetGraphSmoke.exe`; `CookPipelineSmoke.exe`; `PackageBuilderSmoke.exe` | PASS; all three existing CPU/package smokes exited 0 after CLI/core integration. |
| M4 verify command | `AiluBuild.exe verify --package artifacts/m24/AiluTestProj-empty-package-006 --report artifacts/m4-verify-report.json` | PASS; manifest/payload/runtime-support hashes verified and final event returned exit code 0. |
| M4 output path UI compile | `cmake --build --preset build-debug --target Editor -- /m:1` | PASS; BuildWindow exposes an editable output path, native folder picker, and forwards the selected path through `--output`. |
| M4 output picker owner fix | `cmake --build --preset build-debug --target Editor -- /m:1` | PASS; replaced the invisible/blocking legacy Shell browse call with owner-bound `IFileDialog` folder mode and compiled Editor successfully. |
| M4 BuildWindow start validation fix | `cmake --build --preset build-debug --target Editor -- /m:1` | PASS; Build now validates the actual profile text and reports project/profile/task-service failures separately instead of rejecting a displayed profile because of a stale dropdown index. |
| M4 profile-config diagnostic | `cmake --build --preset build-debug --target Editor -- /m:1` | PASS; BuildWindow now reports the exact missing/invalid `Config/BuildProfiles.json` path. Current external `AiluTestProj` has no such file, so live profile selection remains blocked until its project config is supplied. |
| M4 build failure diagnostics | `cmake --build --preset build-debug --target AiluBuild BuildCliSmoke Editor -- /m:1`; `BuildCliSmoke.exe`; invalid-output CLI repro | PASS; diagnostic events include source paths, JSONL output flushes immediately, BuildWindow routes build text through normal engine logs and keeps only generic state in the window, and output-directory validation runs before graph collection. |
| M4 startup/log UI repair | `cmake --build --preset build-debug --target AiluBuild BuildAssetGraphSmoke Editor -- /m:1`; external-project validate repro | PASS; descriptor startup scenes now accept `Assets/...` paths, invalid profile/startup combinations fail before asset traversal with `STARTUP_SCENE_NOT_IN_PROFILE`, and BuildWindow reports build diagnostics through `LOG_ERROR` without a separate log panel. |
| M4 BuildWindow error logging | `cmake --build --preset build-debug --target Editor AiluBuild -- /m:1`; `cmake --build --preset build-debug --target Editor -- /m:1` | PASS; Editor and AiluBuild linked after removing the extra BuildWindow log panel, routing build text through normal engine logs, and keeping only generic build state in the window. |
| M4 output executable/open folder | `cmake --build --preset build-debug --target Editor -- /m:1` | PASS; successful builds resolve the published package from the report, log the `Player.exe` path through `LOG_INFO`, and let Open Folder/Build & Run reuse the resolved package path. |
| M4 runtime artifact root/startup scene | `cmake --build --preset build-debug --target AiluBuild Editor BuildAssetGraphSmoke -- /m:1`; `BuildAssetGraphSmoke.exe`; real AiluTestProj build | PASS; Player reached `Player ready` using `F:/AiluEngine/artifacts/player/...`, the package stage uses the same normalized startup URI as BuildGraph, and the real project build completed with exit code 0. |
| M4 full Debug build | `cmake --build --preset build-debug` | Partial; Engine and Editor linked, but pre-existing `AiluBlenderLiveLink.dll` `LNK1168` file lock prevented the overall build from returning 0. |
| M5.2 Engine/runtime Mesh Artifact Cook and staging | `cmake --build --preset build-debug --target AiluBuild -- /m:1`; `AiluBuild.exe build --project F:/AiluEngine/AiluTestProj/empty.json --profile windows_development --player F:/AiluEngine/artifacts/out/player/bin/x64/debug/Player.exe --output F:/AiluEngine/AiluTestProj/Build/Windows-x64/windows_development-20261023 --no-build-player --build-id empty-20261023-008`; `AiluBuild.exe verify --package ...` | Partial PASS: 15 manifest assets: 11 typed Artifacts (9 Engine Mesh and 2 Texture) plus 4 compatibility documents; 0 diagnostics. No `.fbx` remains in `Data` or runtime-support manifest; each Mesh `.alasset` remains as runtime metadata. Independent verify passed 256 manifest payload/support entries. Package: 267 files / 104,404,307 bytes. 137 HLSL/HLSLI runtime sources remain; `stage-plan.json` still records absolute source paths; Player was not launched from this regenerated package. |


## M5.2 Shader increment — scoped PASS (2026-10-23)

- Baseline HEAD remains `50f49cc8fe0d6b128c23d86b602b3820274f4831`; existing dirty work was preserved. This is the user-authorized
  Shader portion of M5.2, not M4 GUI acceptance or full M5 Release acceptance.
- `ShaderCook` extracts versioned `.ameta` info/property/pragma metadata, conservatively collects built-ins plus project-closure
  Shader inputs, and reuses CPU DXC/reflection/root-signature serialization and ShaderArtifactCache. Graphics, Compute and DXR
  library variants are supported. Export keys cover transitive content, macros/target/mode, actual compiler contents, metadata and
  ABI versions; exported bindings/dependencies are canonicalized. Temporary graphics Shaders do not enter the runtime registry.
- Built-in Shader/Compute/DXR asset documents are explicit Manifest roots. Strict runtime preprocessing reads package metadata;
  cache hydration uses the package logical source/type/pass-or-kernel/variant -> artifact key mapping, with no source dependency
  validation or developer-cache fallback. Release defaults to strict; Development defaults to explicit compatibility unless overridden.
- Missing key/type, catalog mismatch, bad metadata/ABI and corrupt payloads fail before GPU initialization. Player prints the exact
  early Manifest diagnostic to stderr. Packaged mode skips ImGui even in a shared ImGui-enabled Debug Engine, including backend
  initialization, presentation and texture bookkeeping.
- Final package: `C:/Users/liusongchen_e/AppData/Local/Temp/AiluM52-20261023-1510/Build/Windows-x64/windows_development`
  (`m52-final-003`). 89 assets, 79 logical Shaders, 237 variants (including 8 DXR library variants), 430 Data files / 18,530,455 bytes;
  Shader files total 12,953,337 bytes. Data contains zero HLSL/HLSLI/header files, no builder paths in Shader payloads, and no source
  fields in the published stage plan. `verify` passed 429 indexed payload/support entries.
- Build: `cmake --build --preset build-debug` exit 0, including Engine, Editor, Player and Blender plugin. Final log:
  `.artifacts/m52-accepted-debug-build.log`. No preset paths were rewritten. A prior build attempt overlapped this run's Cook
  process and failed its post-build DLL copy; rerunning after Cook exit passed. OneDrive staging also hit `COMMIT_FAILED`; final
  package generation and replacement passed in a non-synced local temporary directory, retaining previous packages.
- CPU regression: `ShaderCookSmoke.exe` PASS for real VS/PS, Compute and DXR DXIL; nested includes and ShaderInterop invalidation;
  warm cache reuse with zero additional compilations; identical cold/warm exported hashes; source-free hydration; undeclared
  variant rejection; corrupt bytecode and intentional compile errors. The test intercepts the device-creation resolution/import
  path and observes zero calls. This is Shader Cook evidence only; the separate M1 device oracle remains deferred.
- Compiler invalidation: isolated runs with real DXC `1.7.2308.7` and Windows SDK DXC `1.8.2502.11` changed all four fixture artifact
  keys while preserving the same source paths. `.artifacts/compiler-baseline.log` and `compiler-changed.log` record the keys.
- Existing regressions: `BuildAssetGraphSmoke`, `PackageBuilderSmoke`, `CookPipelineSmoke`, `BuildCliSmoke` and
  `MaterialShaderLifetimeSmoke` passed. The reusable `Test/ShaderPackageFailureSmoke.py` passed its valid-package control plus
  eight strict failure cases: CLI/native missing key, CLI/native missing variant, ABI mismatch, bad metadata version, corrupt
  metadata and corrupt Artifact. Verify failures return 4; native Player failures return 1 with exact key/catalog diagnostics.
  Result: `.artifacts/m52-reusable-failure-smoke.json`; final source/index checks also passed `.artifacts/m52-native-faults.json`.
- GPU: GTX 1050 / driver 551.61. `ShaderPackageGpuAcceptance` reuses PlayerApp and the real RenderPipeline, hides its run-owned
  window, captures two `FinalBlit` PNGs, asserts zero runtime Shader compilations and exits 0 after normal shutdown. Capture:
  `.../Build/Windows-x64/.previous-m52-final-003/M52Capture/session_1/` (the preserved `m52-final-002` runtime snapshot).
  Frames 4/5 are contiguous at 1600x900; checker floor/sky were visually inspected; adjacent-frame RMS is 0.0225514 in 8-bit RGB,
  P99 = 0. Final `m52-final-003` adds the Shader-document key completeness check; its complete asset and Shader payload manifests
  compare equal to the captured snapshot, and it passes current verify plus native key/variant failure tests.
- Standalone `Player.exe` separately loaded the scene and accepted WM_CLOSE with exit 0; recorded in the preserved
  `.previous-m52-final-001/NativePlayerRun/result.json`. This is separate from the fixed-frame capture harness.
- Limits: conservative built-in enumeration is not optional-feature/variant stripping. GTX 1050 evidence covers the default raster/
  Compute scene path; DXR library compilation is CPU evidence, not GPU DXR acceptance. Full Release binaries, A/B feature scenes,
  read-only Data permissions, DLL pruning and the rest of M5.3-M5.5 remain open. Cold native pipeline creation was slow; no
  performance improvement is claimed. Reports: `.artifacts/m52-summary.json` and `.artifacts/m52-validation.md`.

## Blockers

- 2026-10-21 focused Player repair now passes scene loading and WM_CLOSE (exit 0) at the original package-003 path.
  Player defaults to ImGui OFF; native support omissions and scene-to-window presentation are repaired. A window
  capture shows scene/background but another application occludes its right portion; full visual acceptance remains
  open. Cold compilation took about ten minutes and one cold close exceeded 45 seconds; later unchanged-package and
  final cached runs exited 0 without speculative threading changes. Synced-workspace commit intermittently failed
  and rolled back; verified final staging was published with checked same-parent moves and a retained backup.
  The remaining M2.4 acceptance was confirmed by the user on 2026-10-21; package-006 remains the recorded
  package-generation evidence. Earlier partial-capture notes are retained as historical evidence.
- M0 acceptance blocker remains cleared.
- M1 no-DX12 device-creation oracle remains a deferred acceptance follow-up; M2 is authorized to proceed, but M1 is not fully PASS.
- External build-tree writes use repository preset paths under F:/AiluEngine; source validation succeeded after controlled external authorization.
- M3.1 uses a stable FNV-1a CookKey over GUID/type/platform/config/format/tool version, document bytes, ordered build-input bytes and build-reference CookKeys.
  Payload and metadata writes are atomic; cache hits validate both metadata and payload hash. `project://` must be parsed before
  path formatting because the generic formatter collapses the double slash in the URI scheme.
- M3 typed runtime handoff is now connected through the read-only Manifest: a validated `cooked` file carries the
  AssetArtifactKey into ResourceMgr and Texture/Mesh/Animation handlers. Any missing, corrupt or version-mismatched
  payload fails explicitly instead of reopening PNG/FBX/JSON source.
- The unattended texture cook investigation initially used a malformed TGA fixture whose width/height/bpp fields were
  shifted, causing DirectXTex to read invalid dimensions and exit with `0xC0000005`. After correcting the fixture and
  restoring thread-scoped COM lifetime, the same path produced and revalidated typed Texture Artifacts repeatedly; the
  original failure was in the test input plus per-call COM lifetime, not a general valid-TGA importer crash.
- 2026-10-21 M3 typed package smoke uses real texture, durable mesh and animation fixtures: cooked texture source is
  excluded, `.almesh` remains as durable source, all three cooked payloads are staged and the second package build hits
  all four CookCache records.
- 2026-10-21 M4 live GUI acceptance is intentionally separate from compile evidence: BuildWindow task persistence after
  close/reopen, dirty-asset choice, Build & Run, cancellation during Cook/Stage and CLI/UI manifest parity have not been
  claimed PASS in this session.
- 2026-10-21 M4 implementation replaced the CMake AiluBuild source with a wide-character subcommand CLI in
  `Tools/AiluBuildM4.cpp`; the previous untracked wrapper remains retained but is no longer the target source.
- 2026-10-21 The first Editor configure required reflection output for BuildWindow. The normal AiluHeadTool code-generation
  step produced `BuildWindow.gen.*`; the subsequent Editor build regenerated and linked successfully.
- Historical mesh-only M5.2 note (superseded by the Shader evidence above): the nine RuntimeSupportFiles primitive Mesh assets were added as explicit Engine-domain Manifest roots.
  All nine are consumed through the existing runtime cooked-payload map, and their FBX files are omitted from both
  `Data` and runtimeSupportFiles. Materials, Scene and Shader assets remain document-compatible; `AddRuntimeSupport`
  still stages the full runtime HLSL tree. The package `stage-plan.json` retains builder source paths, and isolated
  Player startup/render has not been checked.

## Next Step

1. Run live Editor acceptance for BuildWindow: profile selection, task progress, Cancel, close/reopen and Build & Run; M4 remains the gated current milestone.
2. Compare an Editor-launched report/manifest against the same CLI request, then test dirty-state and old-package rollback paths.
3. M5.2 Shader cooking is scoped PASS. After the M4 gate, continue M5.3 runtime DLL/config pruning and M5.4 full Release/A-B scene acceptance; keep the recorded Shader capture and failure regressions.
4. Keep the no-DX12 device oracle as a separately tracked M1 follow-up; it is not part of the M4 claim.

## Outcomes

- Planning: complete.
- Implementation: M0 bootstrap, M1 CPU-only graph collector, M2.1-M2.4 loose-package core, M3.1-M3.4 typed incremental cooking/staging, M4 CLI/Editor integration, and the explicitly authorized M5.2 Shader increment are implemented.
- Acceptance: M0 PASS; M1 CPU-only closure and embedded Mesh material owner validation PASS; M2.4 user-confirmed PASS; M3 PASS on focused CPU/package evidence. M4 CLI/core and compile/smoke evidence PASS; live GUI acceptance remains open. M1 no-DX12 oracle remains deferred.

## Known Follow-ups

Pak/VFS, multi-platform, distribution signing, remote cache, DLC/patching; defer until full completion.

## Resume Protocol

New executor: read README.md, this file, and the currently requested milestone file. M4 GUI acceptance remains open; the explicitly authorized M5.2 Shader increment is scoped PASS with evidence above. Do not infer full M4 or M5 PASS. The M1 no-DX12 oracle remains deferred.

## M5.2 package revalidation (2026-10-23, m52-revalidate-004)

Strict package build/verify and all 8 Shader failure cases PASS (79 shaders, 237 variants, no HLSL sources). Native Player loaded the startup scene. First attempt exited 0 after the early polling deadline; the longer retry continued into GPU resource-not-ready warnings and failed to close within 60 seconds, requiring the helper to stop its own process. Full runtime/shutdown revalidation is FAIL and remains unresolved; prior scoped evidence does not override this result. Details: .artifacts/m52-revalidate-report.md. Package: C:/Users/liusongchen_e/AppData/Local/Temp/AiluM52-20261023-1510/Build/Windows-x64/windows_development.


## M5.2 uncompressed texture rerun (2026-10-23)

Build m52-uncompressed-005 and package verify PASS; packaged blue_noise/weather_map/ibl_brdf_lut are kNone. Native startup log 17:59:52, Application initialized 17:59:57, scene loaded 18:02:02 (130s startup-log-to-scene, 125s after base initialization). GPU resource-not-ready warnings and 60s close timeout recur; helper stopped its own process. Runtime/shutdown validation remains FAIL. Evidence: .artifacts/m52-uncompressed-run.md.


## Temporary startup timing rerun (2026-10-23, m52-timing-006)

Debug full build/package verify PASS. INFO timings: Application init 4.051s, RenderPipeline construction 146.291s, included RayTraceGI construction 142.952s / native Compute PSOs 142.866s; OpenScene 55.9ms, initial scene tick/camera 5.1ms; total 151.188s. 224 package shader read/deserialization calls sum to 136.5ms. Four heavy PrimaryRay native PSOs dominate (28.063/29.892/39.259/38.095s). Native scene ready and graceful exit code 0 this run; earlier intermittent close failures are not declared fixed. Temporary logs retained; no optimization applied. Evidence: .artifacts/m52-timing-report.md and m52-timing-summary.json.

## Project descriptor extension migration (2026-10-28)

- `.ailuproject` is now the sole accepted project descriptor extension; its contents remain the existing JSON `ProjectDescriptor` serialization.
- The empty-project template and the validation, OIDN, raster-area, MCP, AiluBuildUI, and Blender performance tools now use or require `.ailuproject`.
- Renamed `empty.json` and `rg_acceptance.json` to `.ailuproject` in both current external `AiluTestProj` roots (C: and F:); Editor session checks showed no live owner.
- Old `.json` references remaining in historical ExecPlan evidence (including earlier rows in this active log) and runtime logs are recorded as-run paths, not current commands; current loaders and tools require `.ailuproject`.
- No build or tests were run in this change.
## AiluBuildUI feedback fixes (2026-10-28)

- The UI now renders structured progress and diagnostics in the log pane and summarizes build-report fields/stages after completion. Low-value LogMgr file-truncation notices are filtered.
- Build output is populated from the selected profile and ProjectDescriptor build directory; Open Output validates the directory and launches that directory through ShellExecute, with the report package path preferred after a build.
- C# build/runtime interaction was not run in this change; acceptance remains open.

## Editor/Player Debug Engine target reuse (2026-10-28)

- `debug` and `player-debug` now configure the same `F:/AiluEngine/build/debug` tree. Both expose Editor and Player targets with the same ImGui-enabled Engine configuration; Player and package outputs stay under `F:/AiluEngine/artifacts/player`.
- `Player` is excluded from the default ALL build. `package_player` explicitly depends on Player and Engine. Packaged Player uses `kPackagedPlayer`, so the shared ImGui-enabled Engine does not create an ImGui layer for the game.
- Engine post-build deployment copies into the Player output root only when `AILU_BUILD_PLAYER=ON`, preventing Editor-only Release builds from replacing the separate runtime-only Player DLL.
- Player Release remains a separate runtime-only configuration with ImGui disabled; its Engine is not shared with Editor Release.
- Validation: `cmake --preset player-debug` PASS; `cmake --build --preset build-player-debug -- /m:1` PASS. A repeated diagnostic build ran CL.exe on 0 files for the unchanged Engine/Player targets. The shared `Engine_d.dll`, Editor copy, Player runtime copy, and staged package copy have identical SHA-256 `9F335FF53CF7A15A67FF920E7C517A2463E43F767C5EC4AA12B5180AD1B1814E`; Player and staged package executables exist.
- No packaged Player launch/render test was run. M4 GUI/runtime acceptance remains open.
