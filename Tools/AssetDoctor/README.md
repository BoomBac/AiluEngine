# Asset Doctor input and output contract

`asset_doctor.Scan(project_file, engine_root, graph_report=None)` is a Python standard-library, CPU-only reader. `engine_root` is the Engine asset mount (normally `Engine/Res`), not the checkout root. Project paths come from the explicit `.ailuproject` descriptor. No discovery of another project or Editor session occurs.

## Verified producer contracts

- `AssetDocument.h` and `AssetDocument.cpp`: top-level `_header`, `_format_version=1`, opaque `_guid`, `_asset_type`, optional `_dependencies`. The engine GUID implementation accepts nonempty strings, including owner-derived embedded identities.
- `BuildAssetGraph.cpp::LoadAssetDatabase`: `assets[]` with `guid`, `path`, `type`; project database is `<Library>/AssetDatabase.json`, engine database is `<engine_root>/assetdb.alasset`.
- Embedded material identity: `<owner>:EmbeddedMaterial:<_local_id>`; explicit `_legacy_slots`, plus `_slot` for identity version 0. SpriteAtlas `_sprites[]._guid` identifies a subasset owned by the atlas.
- `BuildAssetGraph.cpp::GraphJson`: report `version=1`, `profile`, `graphHash`, `nodes[]`. Reference kinds are exactly `runtime_required`, `build_input`, `optional_runtime`; each has `guid`, `ownerGuid`, `origin`. The report does not export roots or project identity.

## Output v1

Namespace `ailu.asset_doctor.scan`, integer `version=1`. Stable ordered `assets`, `sub_assets`, `database_entries`, `diagnostics`, `coverage_gaps`; `graph` is null if unavailable. Assets retain the raw parsed `document` for later type-aware diagnosis. Missing fields remain null or absent; they are not numeric zero. Every identity carries source evidence. Duplicate GUID findings list all source documents.

No timestamp is emitted in the inventory, so the same input yields identical serialized JSON. Unknown graph schema is an error and does not get guessed. Header references alone are incomplete; unavailable build closure is stated explicitly. Directory/file aliases are rejected (OneDrive Cloud storage tags are allowed); traversal, absolute child paths, foreign-domain database entries and junction escapes are rejected. Asset input files are never opened for write.

## Validation

Invoke `Test/AssetDoctor/Run-Acceptance.ps1 -evidence_root <new F:/AiluEngine/TestArtifacts/... directory> -python <existing python.exe>` through the Suite `PeripheralWorkspace.ps1 -action Invoke -resource Cpu` wrapper. It sets only the audited fixture evidence variable and disables bytecode writes. Python 3.10+ is required. No Engine link, GPU, Editor, package installation or CMake registration is required for the standalone reader.

`Diagnose(scan, dependency_report=None)` returns an enriched report without mutating the inventory. Every diagnostic carries `rule_id`, severity, evidence and confidence. References retain producer kind/origin and resolve subasset owners for graph traversal. `ReferenceChain(report, source_guid, target_guid)` returns a deterministic shortest GUID chain or null. Cycles use iterative DFS. Unused entries are only outside the explicitly supplied closure and always `safe_to_delete=false`.

Input-only OneDrive Cloud-family reparse tags are supported using the same `0xffff0fff` mask as the environment tool. Junctions, symlinks and other reparse tags, including in input ancestors, are rejected. No asset producer or core API changed.

The optional `dependency_report` consumes the existing version-1 `dependency-report.json` and retains producer evidence verbatim under `BUILD_GRAPH.<code>`. Actual new-baseline `BuildAssetGraphSmoke` output is checked by `Test/AssetDoctor/Verify-ProducerGraph.py`; it preserves graph hash, all node/reference fields used by the adapter and producer diagnostics.

`DiskUsage(report, artifact_root=None, package_root=None)` inventories project/engine source, existing project `Library/Artifacts`, and optional explicit artifact/package roots. It rejects overlapping roots and links. Aggregates cover category, document asset type and directory. Unattributed sidecars stay unattributed. `logical_bytes` counts file lengths; `unique_bytes` assigns each observed `(st_dev, st_ino)` once across the entire inventory; `exclusive_bytes` is null for hardlinks. These are not filesystem block allocation or GPU residency figures. `disk.unique_bytes` is null if any input is unavailable, while `known_unique_bytes` retains the measured subtotal.

No cache index is exported by DerivedDataCache, so `orphan_cache_candidates` is null and no deletion is offered. No package root means actual package usage is unavailable, never estimated from source or cache. `WriteReports(report, output_directory)` emits deterministic `asset-doctor.json` and a self-contained HTML file with escaped local file links; output within input roots or an existing report is rejected.


CLI: `python -B Tools/AssetDoctor/asset_doctor.py list --project <project.ailuproject> --engine-root <Engine/Res>`.
Use `scan` for diagnostics/inventory, `graph` for typed indexes (optional `--from-guid`/`--to-guid`), or `report --output <new output directory>` for deterministic HTML/JSON and byte accounting. Optional graph/dependency/artifact/package inputs are always explicit. See the task maintainer guide for exits, lifecycle and tested limits. There is no delete or repair operation.

Report output must be a brand-new directory. Existing output directories and dangling report-slot symlinks are rejected. On Windows, non-following CREATE_NEW handles provide exclusive creation instead of relying on Python open(x), which followed a dangling link in the real regression fixture. The stream owns the transferred handle via its fd; failure paths close exactly the owned resource.
