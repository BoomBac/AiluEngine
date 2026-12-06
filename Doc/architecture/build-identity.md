# Product version and component build identity

## Source and ownership

`Scripts/cmake/ProductVersion.cmake` is the product-version source for Engine, Editor, Player and AiluBuild. The initial development line is
`0.1.0-dev`; this does not announce a new release. Increment patch for compatible fixes and minor for features. During 0.x, breaking product changes
also require an explicit minor update and migration/release notes. Remove the prerelease suffix only when publishing a release. Product versions
do not promise C++ ABI compatibility.

`ailu_add_build_identity` adds a private generated translation unit and Windows resource to each component. Its build prerequisite samples Git
revision and dirty state when that component is built; it never updates another component's embedded identity. Generated files are written only
when their contents change. No timestamp header or runtime service is involved. Strings returned by `GetEngineBuildIdentity` and each executable's
own accessor belong to that module and remain valid until it unloads. Engine has no Editor dependency.
Each Git provenance query has a 15-second timeout. An unavailable or stalled query retains `unknown` for its field;
it must never report a failed dirty-state query as clean or block component builds indefinitely.

## Static and runtime queries

Each PE embeds UTF-8 JSON in named `AILU_BUILD_IDENTITY` / `RT_RCDATA` (10). This is the authoritative metadata for that file; the generated adjacent
`identity.json` is a build input, not an independently trusted identity sidecar. Read the resource using data-file mapping without executing code.
Windows VERSIONINFO uses major/minor/patch/0 as its numeric version, the complete product string for FileVersion and ProductVersion, and the
prerelease flag for a suffixed version. Editor's existing icon resource is retained.

Schema 1 fields: `component`, `productVersion`, `sourceRevision`, `sourceDirty`, `architecture`, `configuration`, `compiler`, `buildOptions`,
`requiredEngine`, `buildId`. `sourceDirty` is a string (`true`, `false`, `unknown`); unknown Git provenance is not a clean source declaration.
It describes root-checkout status, including untracked files, with submodule internals excluded; it is not a source-content digest.
`requiredEngine` records compile-time product/configuration/architecture/compiler/options constraints. `buildId` is a SHA256 of these provenance
fields, not a digest of the linked binary and not evidence that two files form a compatible runtime suite. Final binary hashes and suite pairing
use the runtime-suite contract below. Missing Git or an archive with no `.git` reports unknown instead of borrowing a parent repository.

Editor, Player and AiluBuild accept `--version` and `--version-json` before application initialization. JSON returns `componentIdentity` for the
executable itself and `engineIdentity` for the actually loaded Engine DLL. These commands still require loadable DLL imports; use the static PE
resource when the loader itself fails. Startup logs contain both identities. Editor automation sessions retain `editor_version` and optionally
include the same nested identities; old sessions missing these fields remain readable.

## Project provenance

`ProjectDescriptor._engine_version` retains legacy source text and becomes the last successful saving Engine version. Missing/empty values mean
unknown. `_created_engine_version` is optional and set only by public new-project/template creation. Opening an old project never guesses creation
history or writes the descriptor. A differing product version emits a diagnostic and does not replace file-format checks. Explicit successful save
updates save provenance after settings and descriptor writes succeed; write failure returns false. These two files are not an atomic transaction.
No implicit asset migration or global cache invalidation follows a product-version change.
AiluBuild retains TimeMgr and LogMgr through default report-path resolution, report writing and the finished event. Default-path resolution
loads Project provenance and may log a version mismatch; subsystem shutdown follows these operations on both success and validation failure.

## Runtime suite production and consumption

Player identity generation waits for the Engine CMake target to finish linking. It embeds the SHA256 of that exact target DLL as
`requiredEngine.binarySha256` before Player compiles its private identity translation unit and links. Updating only Engine preserves the existing
Player executable and its truthful old binding. Rebuilding `package_player` regenerates the binding, relinks Player when needed, and validates the
new combination. Source product/revision/dirty metadata alone cannot establish this relationship.

`cmake --build --preset build-debug --target package_player` produces the Debug suite at
`${AILU_PLAYER_ARTIFACT_ROOT}/out/player/package/x64/debug`. Engine post-build deployment writes mutable Editor/Test/Player developer bin directories;
it does not write this published suite. The producer assembles a unique candidate sibling, seals and reloads it through `AiluRuntimeSuite`, then
backs up the previous directory and renames the verified candidate into place. A per-configuration file lock prevents concurrent publication.
Failed candidates and previous directories remain available; failed commit attempts restore the previous directory. No recursive deletion prepares
the destination. Required files and target paths come from CMake link targets, rather than a neighboring DLL search.

`RuntimeSuite.json` schema 1 declares producer `ailu-cmake-targets-v1`, `suiteId`, configuration, exact Player/Engine relative names, canonical
embedded component identities and eight final file records (`path`, `role`, `size`, `sha256`): Player.exe, the correct Engine_d.dll/Engine.dll,
dxcompiler.dll, dxil.dll, WinPixEventRuntime.dll, libfbxsdk.dll, and both `Data/Inc/Render/ShaderInterop.h` and `ShaderFeatureInterop.h`.
`suiteId` hashes normalized record contents; it is distinct from a package job's `buildId`. Other resource payloads are validated by their asset
manifest contract. Extra neighbors do not override declared files and are not adopted into a packaged runtime.

`RuntimeSuiteReader` is a synchronous, CPU-only, file-based API with no runtime subsystem owner, thread, singleton or graphics dependency. It reads
PE resources as data, checks AMD64 EXE/DLL shape, the imported Engine DLL name, named/ordinal imports against exports, component constraints and the
embedded Engine byte binding. Load also checks schema, all mandatory roles/paths, record digest, actual file digests and identities. It rejects
reparse aliases and malformed/truncated PE structures. `RuntimeSuiteProducer::Seal` performs the same pairing check before producing a record;
recomputing hashes for an arbitrary mixed directory cannot repair an old Player's embedded Engine binding. This is an integrity/link relationship,
not a signature or a general C++ ABI compatibility matrix.

`PackageBuilder` resolves sibling `RuntimeSuite.json` from an explicit `--player` input before Cook. It copies only declared suite files, preserves
the source record, then reloads the copied record and byte hashes before the existing package backup/commit boundary. New manifest v1 files and
BuildInfo carry `runtimeSuiteId` independently of `buildId`; manifest v1 readers accept old files with no suite ID as unknown. Formal build/verify
reject unknown provenance and explain the official target upgrade path. `--no-build-player --player <suite/Player.exe>` consumes an existing suite.
The default Debug AiluBuild build invokes `build-debug --target package_player` and selects the published package directory. Its build subprocess
receives `AILU_SKIP_TEST_ENGINE_DEPLOYMENT=1`, preventing an attempted overwrite of the Engine DLL already loaded by AiluBuild; no process-global
environment is changed. The explicit Release path retains `build-player-release`; Debug verification does not certify Release output.

Package directory backup, candidate commit and rollback rename operations use a four-second wall-clock budget per operation for Windows
access/sharing/lock errors, with 50/100/200ms capped backoff; other errors return immediately. This covers an observed real-time protection hold
on a copied Engine DLL that released after 2.51 seconds while the producing AiluBuild process was still alive. No protection service is stopped,
excluded or bypassed, and no candidate bytes change after verification. The budget is not a claim that every external scanner will release in time.

Only the short backup/commit/rollback transaction takes an exclusive per-destination sibling `.name.publish.lock`; Cook, staging and static Verify
do not hold it. The lock file remains after release to prevent different file objects from defeating mutual exclusion. A competing publisher fails
explicitly with `COMMIT_BUSY` and retains its verified candidate. Windows moves never replace an existing destination: a non-cooperating process's
new target survives even when it prevents rollback. Previous packages and failed candidates remain recoverable. Persistent rename errors report the
native error category/code and exact source/destination paths; best-effort, read-only Restart Manager queries identify file users when available.
Rollback failure has its own `COMMIT_ROLLBACK_FAILED` diagnostic naming the retained previous package. Successful Cook and static Verify remain
successful facts when publication fails; overall build still fails. Static verification does not establish successful publication or runtime behavior.

Use `AiluRuntimeSuite inspect <Player.exe> <Engine.dll>` to diagnose old imports without metadata, or `validate <RuntimeSuite.json>` to validate a
new suite. Unknown legacy files remain inspectable, but import presence alone is insufficient to promote them into a verified suite. None of these
checks executes the inspected Player or Engine, verifies a first frame, or certifies gameplay.

## Unified static package verification

`PackageVerifier::Verify` is the shared synchronous, read-only backend for PackageBuilder's candidate, independent AiluBuild verify, and the
Editor `BuildVerification::VerifyPackage` adapter. It takes a package directory and optional progress/cancellation reporter; it does not take a
source project, AssetDatabase, Editor session or graphics device. Candidate verification happens before the previous package is renamed.
BuildPipeline reuses that result after commit and maps the exact declared Player path to its published location instead of hashing the package
again after replacing the previous output.

The result and the additive schema-1 report/finished-event `verification` object distinguish `structure`, `runtimeSuite` and `staticDependencies`.
Each can be passed, failed, not_run or canceled; unknown runtime-suite provenance is explicitly unknown and cannot produce overall success.
`runtime` is always `not_run`. The shared JSON serializer also carries success/canceled, exact absolute Player path, suite ID and file/asset counts.
Static success does not mean initialization, first-frame or gameplay success. Existing report fields and CLI options remain available.

Structure checks validate player.json version/manifest mode and Data-relative manifest path, manifest schema, declared paths before file reads,
payload hashes, startup GUID/type/logical URI, EngineConfig JSON and BuildInfo version/build ID/asset count. The suite phase reuses M1 checks and
requires manifest/BuildInfo/suite identities to agree. Dependency checks reuse `BuildAssetGraphCollector::CollectDocumentReferences` for persisted
typed and Header references, require runtime GUID closure and sub-asset owners, and check eager runtime support files and uncooked sidecars.
Build-only source inputs may be absent for cooked artifacts. This does not infer Lua string-path references or change the M4 declaration policy.

Verify reports default to a sibling `<package-name>.verify-reports/verify-<pid>-<tick>.json`, rather than writing BuildReports inside the package.
Explicit report paths inside the package, canonical/junction aliases, hardlinks to package files and alternate data streams are rejected.
The CLI resolves input/report paths before initializing logging and moves only its own process cwd to the outside report directory. It checks the
derived FileAppender log path too, so an outside log hardlink cannot truncate package metadata. WriteReport independently enforces the boundary.
Unsafe report input returns usage error 2; static failure/unknown returns 4; cancellation returns 5; report IO failure returns 10 and never emits
a successful finished event. Failure and cancellation do not repair, rewrite or execute the inspected package.

Editor Build reads the same report and requires all static phases passed with runtime not_run. Its lightweight report adapter resolves only the
suite-declared Player.exe and rejects old reports lacking verification fields; it does not scan arbitrary EXEs or repeat full hashing on the UI
thread. The existing status/progress text states that runtime remains unverified. Only the separate explicit Build and Run/Run action launches
Player. No theme geometry or control contract is changed by this adapter.

## Explicit Player startup evidence

`Player --run-probe <run_id> <fresh-absolute-output-directory>` explicitly enables a PlayerMain-owned `PlayerRunProbe`.
PlayerApp holds a non-owning pointer; the probe binds the existing gameplay event sink before entering Play and detaches its sink/update delegate
before application finalization. Ordinary launch and default build/verify do not install it. Cache, user data, logging and capture paths are redirected
outside the package for this explicit run; player.json, startup scene, multi-thread rendering and graphics jobs settings remain unchanged.

The probe writes started, initialized, first-frame, loop-exited and finalized records with run ID, PID, timestamps, actual module paths/hashes and
scene identity. Capture/exit request files require this run ID and PID. Native capture uses the existing RenderPipeline MainWindowUI request and
ImageCaptureService GPU readback/PNG manifest; completion records include renderer/frame/fence counters. The first-frame protocol record establishes
capture transport, not image acceptance: an initial empty swapchain buffer can complete successfully. `Test/PlayerDeliverySmoke.py` preserves and
rejects blank images and requests fresh production captures within the original first-frame deadline until one satisfies the pixel checks.
Known-scene image review remains separate. This startup-scene acceptance does not certify image/scene correspondence during scene transitions.

The external runner copies and inventories every package file, invokes independent static Verify, launches the exact suite Player with a clean
system PATH, and independently observes its process creation time and loaded Engine path/bytes. It checks actual scene, configuration, capture and
normal-finalization evidence; stale ready files and PNGs are not signals. Installed desktop hook DLLs can only be admitted by explicit paths whose
bytes are pinned before launch and recorded as desktop extensions; suite component names cannot use that exception. Unexpected external modules fail.
Only the owned Popen process may be terminated on timeout. Original package inventory is checked after cleanup. Runtime results remain separate from
static `verification.runtime=not_run`; an expected runtime-negative test passing means it correctly observed failure, never that the package ran well.

## Independent compatibility contracts

Plugin API (`PluginApi.h`), Shader ABI/bindings, Project `_file_version`, Scene format (`SceneAssetDocument`), serialized asset document version,
and Cook importer/artifact versions retain their existing producers and validation rules. Product metadata does not renumber or override them.
For an unknown or failed runtime, inspect the PE resource first, then compare actual Engine imports and the runtime suite manifest; matching product
version, revision or provenance `buildId` alone does not establish binary pairing.
