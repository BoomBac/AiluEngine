# M1 — Accepted CPU foundation

## Result and boundary

**PASS / STOP AT M1 — 2026-12-05.** M1-A1 through M1-A8 pass. M2 has not been read or implemented.
This accepts CPU data/query, durable assets, instance persistence and strict package/CPU loading. Terrain rendering, collision, Editor tools,
MCP, native Player startup and performance are not validated by this milestone.

## Baseline and identity

- Worktree: `C:/Users/BoomBac/.codex/worktrees/terrain-m1/AiluEngine`; branch: `codex/terrain-m1`.
- User-selected baseline: streaming `4f91456a` plus 42 latest uncommitted M5 source/document files, frozen as local `f96e2ce1a45022702351af0ee1adaf3ce07c0f13`.
  This does not accept streaming M5. Original streaming/main worktrees were not modified.
- All evidence below is under `F:/AiluEngine/TestArtifacts/Terrain/M1/20261205-01/`.
- `streaming-baseline-manifest.json` records imported paths, exact byte hashes and exclusions. Exact gitlink dependencies were restored locally without network access.
- `final-source-seal.json`: 2098 source/driver files; SHA256 `bc50b656f17a959f04518bb304b62df6efd638d0c6d360a0c172b141481dd3f3`.
- Authoritative accepted Engine SHA256: `1f6d4b8deb76249d3ad0b8f7512e117534bb0255ce1d5ba108969b727cc561e3`.
- Official Debug suite: `dfd6605448d85cb1f2e43d7eeadc9e19feca101898f01510a28fbfea469bed54`.
- Machine receipt: `final-native-acceptance.json`; all nine necessary native checks pass, source drift empty.

Production source was frozen and compiled in build05. Build06 changed only one Foundation fixture prerequisite (create the destination directory required by Move).
That build also relinked the development Engine DLL, changing its bytes. Final Foundation and PackageVerification run from `native-final/bin/` with the frozen
build05 Engine copied from the paired official suite; the seven previously passing checks used that exact Engine and unchanged executables.
Both DLL identities and the reuse decision are recorded in the receipt. The mutable build/test bin is not the accepted DLL identity.
This is source-byte/binary evidence, not a claim of a clean rebuild from the later acceptance commit.

## Implementation and architecture

- A validated, sealed TerrainAsset owns float heights, four-channel cell weights and stable layer metadata. Copying preserves sealing; moving/assignment cannot remove published data.
- Query uses the h00–h11 diagonal, triangle normals, cell-centered weights, explicit-step region statistics and bounded DDA raycast, including coplanar and near-parallel cases.
- Raw little-endian R16/float32 import records provenance; row zero is minimum Z. No implicit gamma conversion/flip.
- A versioned, bounded, hashed `.alterrain` sidecar is durable source data. Existing authoring transactions write immutable content-addressed sidecars before manifest/database.
  Old bytes/current/revisions and visible dirty state survive actual Windows manifest-lock save failure and corrupt reloads.
- Existing Catalog/Registry/load/authoring paths handle Terrain. Texture identities are typed OnDemand metadata; strict build closure still retains/cooks actual layer textures.
- TerrainComponent persists configuration and AssetRef through the shared Scene/Prefab serializer and Play clone path. Queries check the complete parent translation chain and states.
- `PackageManifest` normalizes sibling native payload paths before the original containment check, supporting cross-directory moves without weakening root checks.
- Current architecture is documented in `Doc/architecture/terrain.md` with asset/scene/index links. No renderer, Jolt state, parallel cache, global instance map or AI service was added.

## Acceptance evidence

| Criterion | Independent evidence | Result |
| --- | --- | --- |
| M1-A1 | 129²/1025² negative flat and analytic plane, independent-axis dimensions, geometric normals/slope, boundaries; actual parent/world translations | PASS |
| M1-A2 | Saddle h00/h10/h01=0,h11=4; diagonal midpoint 2m and both triangles/+Y normals | PASS |
| M1-A3 | 80 rays with seed1977 against independent brute plane/barycentric oracle; axis/boundary/corner/coplanar/zero/max-distance; 2049² tiny-cell near-parallel | PASS |
| M1-A4 | Height/weight tile interior, edge, corner and outer boundary influence; shared authoritative samples | PASS |
| M1-A5 | Exact height/weight/metadata round trip, invalid/private candidate preservation, held exact versions and increasing publication revision including return to old hash | PASS |
| M1-A6 | NaN/invalid layout/layer/weights/import, checksum/truncation/UINT64_MAX length/traversal, typed texture mismatch/missing; real locked save and recovery | PASS |
| M1-A7 | Two shared-asset instances at different translations; duplicate/disabled/Prefab/Scene JSON/actual CPU Play; cross-directory move/reload; strict package and hidden-project CPU load | PASS |
| M1-A8 | Debug ALL_BUILD + focused targets + paired suite; six direct regressions plus package negatives; diff/generated review | PASS |

Final native results:

| Check | Result | Evidence |
| --- | --- | --- |
| TerrainQuerySmoke | 237 checks, 0 failures | logs/TerrainQuerySmoke-final.log |
| TerrainFoundationSmoke | 105 checks | foundation-05/result.json; logs/TerrainFoundationSmoke-final2.log |
| AssetReferencesSmoke | PASS scene21/prefab19 | logs/AssetReferencesSmoke-final.log |
| ResourceRegistrationSmoke | 52 checks | logs/ResourceRegistrationSmoke-final.log |
| AssetPersistenceSmoke | 111 checks | logs/AssetPersistenceSmoke-final.log |
| SceneAssetSeparationSmoke | 90 checks | logs/SceneAssetSeparationSmoke-final.log |
| Physics3DSerializationSmoke | 7 groups, worlds/SDK allocations/errors zero | logs/Physics3DSerializationSmoke-final.log |
| BuildAssetGraphSmoke | CPU closure, diagnostics and deterministic reports PASS | logs/BuildAssetGraphSmoke-final.log |
| PackageVerificationSmoke | 82 checks, read-only traversal/missing/dependency/identity/tampering negatives | final-package-verification/report.json |

The final strict package has 5 assets (Scene, two Terrains, Texture2D, compute Shader) and one cooked shader record.
Terrain and its layer enter closure through ordinary Scene/Terrain references; the minimal compute Shader is an explicit supplemental strict-package prerequisite.
The package contains native terrain payload and cooked real texture. Project Assets and its Library/DDC were moved away during CPU loading, then restored.
Runtime mounts pointed to package Data; package bytes remained identical. This does not prove native Player startup or OS-level denial of all authoring directories.

## Build/failure history

- Configure01 failed on a local preset reference after isolation redirection; fixed locally. Configure02 lacked new generated headers; normal unchanged AHT bootstrap generated them.
  Configure03 passed. No generated file was hand edited.
- Build01: default ALL_BUILD succeeded; TerrainFoundationSmoke failed C2027/C2039 because the test omitted `PrefabAsset.h`. Include fixed.
- Build02 passed focused targets and paired package_player. Build03/04 were test-only fixture repairs: `dynamicReferencePolicy=error` is unsupported (use strict);
  strict packaging requires a real declared Shader. No package policy/production assertion was weakened.
- Foundation01/02 failed after 83/85 checks; Foundation03 passed100 before final review. All original logs/fixtures remain.
- Independent review found the move-constructor mutation hole, sibling-path packaging issue and near-parallel threshold counterexample; all were batch-fixed and re-reviewed without blockers.
- Build05 passed ALL_BUILD, M1 acceptance targets, PackageVerificationSmoke, BuildAssetGraphSmoke and package_player.
- Final-query237 and six old regression checks passed. Foundation04 failed at the new Move case because the destination directory had not been created.
  Existing Move deliberately requires it. Build06 compiled only the fixture correction; Foundation05 passed105 and PackageVerification passed82.
- Total six build invocations: two concentrated implementation/review builds, focused suite completion and small test-only corrections. No further rebuild for commit identity.
- Final staged whitespace review: handwritten files pass. The unchanged AHT generator emits a trailing space on `#endif` in each of the two new generated headers;
  the complete staged check reports exactly those two lines. Generated bytes are retained as normal generator output rather than hand edited or expanding this task into generator work.

## Reproduction and resume

Use the frozen `native-final/bin/` for the accepted DLL/executable set, and fresh F-drive fixture directories.

```powershell
$evidence = 'F:/AiluEngine/TestArtifacts/Terrain/M1/20261205-01'
& "$evidence/native-final/bin/TerrainQuerySmoke.exe"
& "$evidence/native-final/bin/TerrainFoundationSmoke.exe" '<fresh-F-fixture>' "$evidence/binaries/player/out/player/package/x64/debug"
& "$evidence/native-final/bin/PackageVerificationSmoke.exe" '<fresh-F-verifier>' "$evidence/foundation-05/package"
```

Before further builds inspect local CMakePresets/CMakeUserPresets and F binary ownership. They are environment-only and excluded from commits.
Read AGENTS, README, progress and this acceptance record; preserve evidence and current work. **STOP AT M1; start M2 only after a new user instruction.**
