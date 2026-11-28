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

Use `AiluRuntimeSuite inspect <Player.exe> <Engine.dll>` to diagnose old imports without metadata, or `validate <RuntimeSuite.json>` to validate a
new suite. Unknown legacy files remain inspectable, but import presence alone is insufficient to promote them into a verified suite. None of these
checks executes the inspected Player or Engine, verifies a first frame, or certifies gameplay.

## Independent compatibility contracts

Plugin API (`PluginApi.h`), Shader ABI/bindings, Project `_file_version`, Scene format (`SceneAssetDocument`), serialized asset document version,
and Cook importer/artifact versions retain their existing producers and validation rules. Product metadata does not renumber or override them.
For an unknown or failed runtime, inspect the PE resource first, then compare actual Engine imports and the runtime suite manifest; matching product
version, revision or provenance `buildId` alone does not establish binary pairing.
