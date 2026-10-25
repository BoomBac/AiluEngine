# String API cleanup

## Purpose
Remove the String/WString migration adapters. Business text and logical URIs use UTF-8;
native filesystem locations use Path. UTF-16 conversion belongs at required external API boundaries.

## Scope / Non-goals
Asset and ResourceMgr APIs, asset handler contexts, FileManager and window title adapters, and their callers.
Preserve GUIDs, serialized field names, asset versions, resource ownership, publication and threading.
Do not rewrite unrelated dirty changes or generated reflection files.

## Architecture constraints
Read architecture/index.md and asset-system.md; source is authoritative. Reuse existing strict conversion
and URI resolution. Do not introduce another adapter family or a global service.

## Relevant files
Engine/Inc/Assets/{Asset,AssetCommon}.h; Framework/Common/{ResourceMgr,FileManager,Window,Path}.h;
corresponding implementations; Editor/Player/plugin consumers; encoding and asset smoke tests.

## Current milestone
Completed: implementation, static audit, Debug builds and CPU regression matrix.

## Progress
- [x] Audit: confirmed AssetPathWide, wide Asset constructors, wide logical ResourceMgr APIs,
  mixed handler contexts, duplicate FileManager and window title interfaces.
- [x] M1: FileManager and window cleanup; focused checks and Debug build.
- [x] M2: asset/resource/handler URI and native path migration; consumers and Unicode regression.
- [x] M3: final API audit, architecture update and full Debug build.

## Decision Log
- 2026-10-25: user explicitly requires no compatibility layer and a simple architecture.
- Existing workspace has extensive uncommitted encoding migration changes; preserve them.

## Surprises & Discoveries
- Ordinary sandbox reads deny access to some source and Git objects; elevated read inspection works.
- Original encoding ExecPlan is now under completed; this cleanup is tracked independently.
- Doc/exec-plans/TEMPLATE.md does not exist in this checkout; use the required sections directly.

## Validation
- `cmake --build --preset build-debug`: exit 0; Engine, generated reflection code, BlenderLiveLink and Editor.
- `cmake --build --preset build-debug --target ailu_test_targets ShaderPackageGpuAcceptance`: exit 0.
  The latter compiles PlayerApp; no GPU acceptance execution is implied.
- Final current-binary CPU runs all exited 0: StringEncodingSmoke, PathEncodingSmoke, UnicodeTextSmoke,
  AssetPathSmoke, ScriptRegression (13/13), BuildAssetGraphSmoke, CookPipelineSmoke, PackageBuilderSmoke,
  PlayerBootstrapSmoke, AssetMigrationSmoke replay, AssetImportEncodingSmoke.
- Static scan: no source references to AssetPathWide, wide window title adapters or EncodeResourceKey;
  the scoped Asset/ResourceMgr/handler/FileManager/window public interfaces have no WString adapters.
- All changed long lines were formatted locally at 120 columns. Own baseline diff reviewed; no unrelated
  dirty changes were reverted. One whitespace-only line left by constant removal was cleared.
- GUI startup, live browser operations, native Blender and visual/capture acceptance: NOT RUN.

Evidence: `C:/Users/BoomBac/AppData/Local/Temp/ailu-string-cleanup-606dafe6/results.txt` and per-test logs.
Final build logs: `%TEMP%/ailu-string-cleanup-final-build2.log`,
`%TEMP%/ailu-string-cleanup-verified-tests-build.log`. No full build logs are embedded here.

### Replay fixture provenance
The original Fixtures directory is absent in this checkout. Recovered the old generated Script oracle
from `%TEMP%/AiluAssetMigrationSmokeLogs/340ea8a7-3926-409c-94d1-3121a207f6c1` into a new isolated
`replay-clean` directory, without changing the source copy or regenerating its observations/DDC.
Observed GUID `01234567-89ab-cdef-0123-456789abcdef`, source hash `13932247831423851000`, DDC key
`9416325390373228621` and revision `2` match the prior oracle; document round trip is byte exact.
Scene validation uses the existing empty_scene.almap. The supplementary version-1 Prefab fixture is
newly generated for this run; it is not claimed as the missing original frozen Prefab fixture.

An initial recovered replay copy contained extra audio/Prefab database entries from a prior replay.
Its Prefab URI conflicted with the supplementary fixture GUID, and the test dereferenced a failed
registration. A local-PDB diagnostic confirmed Asset::As on that null result. Switching to the clean
single-asset oracle passed the full replay. The test now checks registration before dereferencing;
all temporary stage diagnostics were removed. No production Prefab change was needed.

## Outcomes
Implementation: removed Asset/window/FileManager adapters; ResourceMgr and handler URIs are UTF-8,
native locations are Path. No new singleton or ownership layer. Reimport automation calls existing
ReimportAsset, preserving identity and publication instead of delete-plus-import.
Builtin external texture references resolve through mounts before native loader calls; handler loads
receive canonical UTF-8 URIs. Encoding validation runs at index insertion, not on every UTF-8 map lookup.
The scoped cleanup is complete with the build and CPU evidence above. Interactive/visual gates remain unexecuted.
