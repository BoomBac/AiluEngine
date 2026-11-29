# Legacy volume preview render audit

## Purpose / Scope / Non-goals

Verify the existing 3D preview's rendering before migrating it into Graphics Analyzer, as explicitly requested on 2026-11-28.
Inspect the actual producer/input semantics and verify a small known-volume GPU fixture. Do not migrate UI or change production rendering during this audit.

## Architecture Constraints / Baseline

The existing Texture3DView owns a VolumeTexturePreviewPass registered in the global output graph. It currently imports FogAccum and offers three orbiting
orthogonal slices or a 32-step raymarched cube. Shader source is texture3d_drawer.hlsl. Background is DarkGray; default target is RGBA8 UNorm.
Preserve all parallel changes and avoid launching the shared Editor. Temporary logs/images belong under
F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261128-volume-render-audit-01.

## Target Outcome / Relevant Files

An evidence-backed PASS/FAIL for old volume compositing, with source-confirmed findings separated from GPU-verified behavior and untested risks.
Owning sources: Engine/Src/Render/Features/MiscPasses.cpp, Engine/Res/Shaders/hlsl/texture3d_drawer.hlsl,
Engine/Src/Render/Shader.cpp, volumetric_light.hlsl, Editor/Src/Widgets/RenderView.cpp and EditorLayer.cpp.
Independent fixture: Test/VolumeTexturePreviewValidation.h and RhiValidation VOLUME-PREVIEW-AUDIT.

## Milestones / Current Milestone / Progress

One audit milestone; migration remains gated on rendering correctness.
- [x] Locate old renderer, input source and ownership.
- [x] Pause migration; inspect shader/material/producer semantics.
- [x] Park incomplete migration-only edits without disturbing prior integer/BC/pick work.
- [x] Run bounded known-volume GPU test and record actual results (native01: 3 passed / 4 numerical failures / no setup failures).
- [x] Report findings and update the migration gate (rendering FAIL; do not migrate unchanged).

## Decision Log

- Do not port an unverified renderer into the new module.
- Use correct premultiplied over as the acceptance oracle; the old double-alpha formula is diagnostic only.
- Keep old production files unchanged throughout verification. A failing render check is an audit finding, not a reason to weaken expected values.
- The two partially edited CapturedTextureImage files were parked under paused-migration with their reviewed delta and restore proof, then restored byte-for-byte
  to the previous accepted integer/BC baseline. Old 3D UI/pass/shader files remain unchanged.

## Surprises & Discoveries

- Volume RGB is already premultiplied by accumulated opacity, while Blend Src maps to SrcAlpha and multiplies it again.
- GPU confirms viewpoint-dependent repeated compositing: the -Z float result matches one wrong double-alpha blend; +Z matches two such blends.
- Actual cube vertices span [-0.5,0.5], while the shader marches [-1,1]. Metadata culling bounds [-0.51,0.51] include padding and are not the geometry.
- Volume sampling ignores _Mipmap; slice sampling uses explicit mip.
- FogAccum alpha is accumulated transmittance, while generic volume integration treats alpha as density.
- saturate and the default 8-bit target do not preserve HDR/negative source values.
- Old slice geometry uses 1-2*s while volume coordinates use (position+1)/2, requiring orientation verification.
- Old slice UI callbacks reference a stack parameter object; ordinary mouse hover can overwrite a manually entered camera position. These are source-only
  interaction findings, separate from the volume-compositing check.

## Validation

build-debug RhiValidation PASS after an initial F-disk-full build failure. Only our previous private-build .obj/.pch intermediates were removed to free space;
source, binaries, PDB symbols and prior capture/report evidence were retained. The independent fixture explicitly waits for source upload before recording.
Native01: 7 cases, all 63 RGB channels collected, setup_failed=0, 3 passed (empty volume both directions and default slice), 4 numerical failures
(density 0.1, ±Z cameras, default RGBA8 and fixture-only RGBA32F targets). D3D debug errors=0. Actual _Color=white and _Mipmap=0.
Native02 repeats the same result after correcting the test oracle to actual vertex min/max (±0.5): 3 passed / 4 numerical failures / 63 RGB channels,
zero setup failures and zero D3D debug errors. All source uploads retired before draw recording; actual material defaults are white / mip 0.
The uniform float center from -Z is (0.16123623,0.18840845,0.21558070), matching one wrong double-alpha blend within 3.75e-8.
The same source from +Z is (0.13525209,0.18063840,0.22602475), matching two such blends within 5.09e-8. Correct single-over for actual geometry is
(0.20906346,0.25438077,0.29969809). The diagnostic models never replace the correct acceptance oracle.
Primary agent inspected actual readback visualizations for both float cameras and default slice. They visualize target RGB with one linear-to-sRGB
transfer and no second alpha composite. This is target-image inspection, not a native Editor interaction acceptance.
Uniform-volume reference: A=1-exp(-2*density*length), comparing correct single-over to native readback. Six-axis orbit, mip/HDR and orientation ramps
are source-audited or explicitly untested, not silently included in GPU acceptance.

## Known Follow-ups / Blockers / Outcomes / Resume Protocol

Audit completed: old volume rendering FAIL; migration correctness gate remains unmet. No old preview class, entry point or renderer was changed/deleted.
Next step is to repair blend/face selection/box coordinates and define the alpha meaning of the selected source, then rerun VOLUME-PREVIEW-AUDIT before migration.
Do not claim mip/HDR, six-axis orbit or slice-orientation acceptance from this bounded test. Full evidence: audit-report.md and validation-result.json under the task root.
Preserve failed evidence.
Resume by reading this record, current owning sources and git status; do not treat a GPU fence or a visible texture as proof of correct compositing.

## Follow-up closure — 2026-11-28

The FAIL verdict above describes the unchanged renderer at audit time and is preserved. The user then authorized repair followed by migration.
`Doc/exec-plans/completed/AiluEngine_GraphicsAnalyzer_Volume/` records the separate accepted M1 repair (28 strict cases) and M2 Analyzer integration,
with CPU/GPU/native UI/paired-theme acceptance and all subsequent failed/intermediate runs retained. The legacy UI class/entry were removed only after
repair passed. This audit is closed and archived with that follow-up; it is not retroactively relabeled PASS.
