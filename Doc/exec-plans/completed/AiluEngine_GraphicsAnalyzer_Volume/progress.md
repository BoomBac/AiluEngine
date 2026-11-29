# Progress

## Current Milestone / Progress

Complete: M1 rendering correctness and M2 Analyzer integration accepted on 2026-11-28.
- [x] Read previous audit and owning sources; preserve prior accepted integer/BC/pick baseline.
- [x] Freeze M1 renderer/source-entry fixes and 28 independent cases before the consolidated Debug build.
- [x] Repair renderer, add independent focused cases and pass M1.
- [x] Open M2 only after M1 native acceptance.
- [x] Complete Analyzer migration and serialized legacy-layout compatibility.
- [x] Complete CPU/GPU/native Light/Dark checks, source preservation and cleanup.

## Decision Log

- User explicitly authorized repair then migration on 2026-11-28.
- Use raw fog source-function RGB / extinction A for density rendering. Cumulative FogAccum is raw-slice data, never reinterpreted as density.
- Retain complete captured 3D mip on CPU for XYZ planes/picks; no new historical GPU-volume raymarch in M2.
- Per-milestone builds consolidate edits. Preserve earlier audit failures and source evidence.
- Fog graph labels describe stable current/history roles; physical double-buffer names remain unchanged and expected-name guards stay enabled.
- CPU volume reservation includes the immutable current plane and the legacy Texture2D's retained RGBA32F upload backing, as well as the complete volume.

## Surprises & Discoveries

See the preceding render audit for proven defects. F disk space is limited; only our reproducible private build intermediates may be cleaned, preserving sources,
binaries, symbols, screenshots and reports. Copied private source timestamps must force recompilation when content changes.

## Final Validation / Blockers

- Main/private Editor build06 PASS; Engine/RhiValidation build05 PASS. All builds use build-debug; private linking retains Debug PDBs.
- CPU PASS: image conversion/budget/XYZ/exact integer 2059, layout 75, Analyzer model 168, canvas model 4495 checks.
- Final VOLUME-PREVIEW PASS: 34 graph cases, 68 Live + 68 Captured volumes, 1020 voxel picks, 10 projection/gate cases, D3D errors 0.
- Regressions PASS: M1 28 cases; formats 56 images / 2336 texels; integer/BC 40 cases / 2944 exact components; capture 344 checks / 43 images.
- Native UI round02 all PASS, including 11-control Light/Dark geometry. Extra Volume Alpha round03 and 2D color/uint pixel-pick regression PASS.
- Primary inspected final orbit/Volume Alpha, captured XYZ and actual paired-theme PNGs. The fixture's low opacity can blend almost into the RGB background;
  Alpha shows the integrated opacity and volume geometry. Numerical correctness comes from the independent known-source GPU oracles.
- Old layout migrated at original Analyzer id34; 14 unrelated relative layouts match. Normal startup without a legacy leaf independently reproduced
  Scene/Game ID renewal and OS window placement; these are not transformations performed by migration.
- Both owned private Editors exited normally with code0 and released their Desktop leases. No commit/push or shared Editor launch.
- Final product-source parity 74/74 and unrelated/configuration baseline hashes 9/9; final-validation.json and final-visual-review.json record acceptance.

No blockers. Evidence root: F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261128-volume-fix-migrate-01.

## Historical validation / Discoveries

M1 Debug build PASS. Native01: 27/28 cases passed, zero setup/D3D errors. Two nearest-sample XYZ checks landed at an ideal texel boundary;
tests-only off-axis camera probes now avoid that ambiguity with the strict ray-plane/floor oracle unchanged. Original evidence is retained.
Native02 PASS: 28 cases / 252 RGB + 84 alpha checks, zero setup/D3D errors, including actual XYZ world-plane/ramp mapping,
all six camera directions, interior/max-distance camera, mip/HDR/density/tint and cumulative-data rejection.
M2 layout smoke PASS: 75 checks, covering standalone/tab/split/duplicate/floating roots, placement-only migration, recursive tab selection,
template redirects, subtree geometry after split promotion and idempotence. Initial standalone link required importing the existing Engine DLL;
the test still performs no GPU initialization. CPU compilation also exposed an unqualified Math::Vector3f in a self-contained shared header, now corrected.
Main Debug Editor and CPU targets build PASS. CPU PASS: CapturedTextureImageSmoke 2059, Layout 75, AnalyzerModel 168 and CanvasModel 4495 checks.
The fully private Debug Editor build is running from frozen product sources; 9 unrelated/configuration baseline hashes match at midpoint.
Initial M2 RhiValidation compilation found test-only enum ambiguity and a string/const-char diagnostic mismatch; corrected build02 PASS.
Native01 was INCOMPLETE during asset initialization: the shared Blit shader already occupied the 3-bit hash's eight pass slots, so added passes asserted.
Repair moves typed 3D planes to an independent shader, preserving the existing pass/hash ABI. No numerical comparison ran in that failed launch.
The private cold build reached Editor link but exhausted F disk (LNK1140). Only its reproducible Engine .ilk cache was removed; private Debug linking
now uses /DEBUG /INCREMENTAL:NO and retains PDBs. Shared presets, build caches and evidence are untouched; private reconfigure PASS.
Main/private build02 PASS; product-source parity 73/73. Blit is restored byte-for-byte to the accepted integer/BC baseline; 3D uses three independent passes.
Native02 passed float XYZ mip0/mip1/1x1x1-tail comparisons before the first uint was rejected by an overly strict SHADER_SAMPLE capability gate.
Typed planes need SHADER_LOAD; filtering/SAMPLE is required only for projected float modes. Correcting admission without changing the numerical oracle.
Build03 main/private PASS. Native03 progressed through float and integer X/Y comparisons, then hit the existing 6-bit Shader ID limit because independent
Debugger instances each created the same shader. Switch to the existing ResourceMgr shader-asset cache and a shader sidecar; do not widen the hash ABI
or weaken the test. Preserve this failed run, including its crash stack and partial pixel CSV, as an incomplete gate.
Build04 main/private PASS. Native04 VOLUME-PREVIEW PASS: 34 graph cases / 68 Live + 68 retained volumes, 396 Live texels and 1020 exact voxel picks;
serial/jobs, selected Before/After, later same-physical writes, immutable history, shared shader asset, real fence Pending and freeze checks all pass.
Ten projection/gate cases also pass (9 images, 10 capability rejections, 1 stale-generation rejection). D3D callback errors 0.
M2 remains open for native regressions, actual Editor controls/paired themes, final source preservation and cleanup.
All four native regressions PASS with D3D errors 0: original 28-case Volume audit, FORMAT-PREVIEW, INTEGER-BC and CAPTURED-TEXTURE.
Final static review found default-off pass-index scans in the empty observer path; one early return removes that O(N²) lookup work without changing active
observers. Main/private build05 and final active/empty observer checks precede the actual Editor run. Product-source parity before this guard was 74/74.
Build05 main/private PASS; final VOLUME-PREVIEW and CAPTURED-TEXTURE checks PASS with D3D errors 0.
Native UI round01 PASS: real Fog current/history labels, XYZ limits, orbit/wheel/reset, Density-only Volume, accumulation raw slices, freeze,
full-mip retained XYZ coordinates, raw-alpha picks and Light/Dark geometry for 11 controls. Actual PNGs inspected in both themes.
Visual QA found the inherited default camera framed the unit cube too small; Editor-only default/reset distance is reduced by four and projection guidance
is shown immediately. Build06 and round02 will recheck that improvement. Engine/GPU oracle is unchanged.
Legacy startup/persistence: old Texture3DView is replaced by one Analyzer at original id34; 14 unrelated relative layouts match. The initial strict
native comparison is retained separately: Application selects the OS main-window position, and startup recreates SceneView/GameView leaves with new IDs.
The exact serialized migration smoke independently preserves unrelated IDs/geometry; native checks compare these recreated leaves by type/parent/relative rect.
Owned round01 Editor exited normally (code0), with its Desktop lease released. Shared workspace was never launched.
No blocker established. Evidence root: F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261128-volume-fix-migrate-01.

## Next Step / Outcomes

Implementation and scoped acceptance complete. Archive with the preceding audit; stable contracts are recorded in architecture rendering,
render-graph and editor-runtime-boundary documents. Retain all earlier failures and private provenance for reproduction.
