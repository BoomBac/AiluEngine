# Asset Doctor input and output contract

`asset_doctor.Scan(project_file, engine_root, graph_report=None)` is a Python standard-library, CPU-only reader. `engine_root` is the Engine asset mount (normally `Engine/Res`), not the checkout root. Project paths come from the explicit `.ailuproject` descriptor. No discovery of another project or Editor session occurs.

## Verified producer contracts

- `AssetDocument.h` and `AssetDocument.cpp`: top-level `_header`, `_format_version=1`, opaque `_guid`, `_asset_type`, optional `_dependencies`. The engine GUID implementation accepts nonempty strings, including owner-derived embedded identities.
- `BuildAssetGraph.cpp::LoadAssetDatabase`: `assets[]` with `guid`, `path`, `type`; project database is `<Library>/AssetDatabase.json`, engine database is `<engine_root>/assetdb.alasset`.
- Embedded material identity: `<owner>:EmbeddedMaterial:<_local_id>`; explicit `_legacy_slots`, plus `_slot` for identity version 0. SpriteAtlas `_sprites[]._guid` identifies a subasset owned by the atlas.
- `BuildAssetGraph.cpp::GraphJson`: report `version=1`, `profile`, `graphHash`, `nodes[]`. Reference kinds are exactly `runtime_required`, `build_input`, `optional_runtime`; each has `guid`, `ownerGuid`, `origin`. The report does not export roots or project identity.

## Output v1

Namespace `ailu.asset_doctor.scan`, integer `version=1`. Stable ordered `assets`, `sub_assets`, `database_entries`, `diagnostics`, `coverage_gaps`; `graph` is null if unavailable. Assets retain the raw parsed `document` for later type-aware diagnosis. Missing fields remain null or absent; they are not numeric zero. Every identity carries source evidence. Duplicate GUID findings list all source documents.

No timestamp is emitted in the inventory, so the same input yields identical serialized JSON. Unknown graph schema is an error and does not get guessed. Header references alone are incomplete; unavailable build closure is stated explicitly. Directory and file reparse points are rejected; traversal, absolute child paths, foreign-domain database entries and junction escapes are rejected. Asset input files are never opened for write.

## Validation

Invoke `Test/AssetDoctor/Run-Acceptance.ps1 -evidence_root <new F:/AiluEngine/TestArtifacts/... directory> -python <existing python.exe>` through the Suite `PeripheralWorkspace.ps1 -action Invoke -resource Cpu` wrapper. It sets only the audited fixture evidence variable and disables bytecode writes. Python 3.10+ is required. No Engine link, GPU, Editor, package installation or CMake registration is required for the standalone reader.
