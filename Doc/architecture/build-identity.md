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
are the separate PlayerDelivery M1 contract. Missing Git or an archive with no `.git` reports unknown instead of borrowing a parent repository.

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

## Independent compatibility contracts

Plugin API (`PluginApi.h`), Shader ABI/bindings, Project `_file_version`, Scene format (`SceneAssetDocument`), serialized asset document version,
and Cook importer/artifact versions retain their existing producers and validation rules. Product metadata does not renumber or override them.
For an unknown or failed runtime, inspect the PE resource first, then compare actual Engine imports and the runtime suite manifest; matching product
version, revision or provenance `buildId` alone does not establish binary pairing.
