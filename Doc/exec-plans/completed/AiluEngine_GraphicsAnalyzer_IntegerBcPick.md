# Graphics Analyzer integer / BC preview and pixel pick — Accepted 2026-11-28

## Purpose / Scope / Non-goals

Continue the existing native Graphics Analyzer: support all declared uint/sint and BC1–BC7 color formats in Live and Captured preview,
and inspect selected pixels with coordinates, subresource and qualified source identity. Preserve parallel workspace edits.
No MSAA/3D support, compressed texture editing, renderer refactor, commit or push.

## Architecture Constraints

Renderer owns Live requests; immutable captured CPU images own historical values. GPU readback follows actual fences and existing ImageCapture transport.
UI upload and interaction stay on the main thread. Integer picking must preserve values beyond float32's exact range. BC decoding reuses DirectXTex;
no third-party source changes. Native typed uint/int views use matching shaders. No GPU-idle wait or continuous readback for idle picking.

## Baseline / Target Outcome

Baseline: 26 float/normalized colors, D16/D32 capture, explicit array/cube views and RGBA32F previews; no integer/BC preview or pixel picking.
Target: typed format coverage, immutable exact integer pick values, decompressed BC values, and native coordinate-correct picking in both sources.

## Relevant Files

- Engine Render/FrameDebugger/CapturedTextureImage and CapturedTextureCapture
- Engine Render/RenderGraph/DebugTexturePreviewTypes, RenderGraphTextureDebugger and RenderGraph
- Engine/Res/Shaders/hlsl/blit.hlsl; Renderer request facade
- Editor TexturePreviewWidget and RenderGraphTexturePanel
- Test CPU image smoke, GPU format validation and native UI acceptance

## Milestones / Current Milestone

Accepted: one independently verified formats and picking delivery milestone. CPU conversion, typed Live rendering and native UI were integrated and verified.

## Progress

- [x] Inspect current dirty workspace, existing ownership and relevant architecture/UI contracts.
- [x] Implement integer and BC conversion, budgets and exact integer storage.
- [x] Implement native typed Live preview and explicit one-shot pixel acquisition.
- [x] Implement native pixel interaction and source-qualified status.
- [x] Run focused CPU/GPU checks, build-debug and native Light/Dark interaction acceptance.

## Decision Log

- Preserve all existing dirty files; assigned agents edit disjoint owning files. No reset, checkout or shared Editor launch.
- Keep prior preview-format evidence immutable. New evidence root: F:/AiluEngine/TestArtifacts/GraphicsAnalyzer/20261128-integer-bc-pick-01.

## Surprises & Discoveries

- BC readback footprints may round small mips to a block; consumers must receive logical mip dimensions, not the copy footprint extent.
- Existing CubeMap creation rejects compressed formats and its upload assumes texel byte rows; block-aware backing/upload is needed for real BC face previews.
- Review caught click jitter altering pan and long identity text hiding pick values. Click movement now waits for the drag threshold; values precede identity.
- An isolated overlay preserved source timestamps older than its cold-built objects. Native UI01 exposed the stale caption; changed private sources were
  explicitly touched/rebuilt, and final UI03 verifies the actual final caption in presented screenshots. Main-workspace builds were unaffected.

## Validation

CPU smoke PASS: 1992 checks, including all 21 integer and 14 BC formats, exact uint32/sint32 extremes, block padding/small mips, budgets and source coordinates.
Final main Debug Editor/RhiValidation/CapturedTextureImageSmoke build and final private Editor build PASS.
Existing CAPTURED-TEXTURE regression PASS: 343 checks, 43 images, 1352 texels, actual transient reuse and cancellation/fence checks, zero D3D errors.
Existing FORMAT-PREVIEW regression PASS with zero D3D errors. INTEGER-BC native02 PASS: 40 cases, 80 Captured + 80 Live images, 1732 texels,
2944 exact integer component checks and zero D3D errors. All 21 integer / 14 BC formats and array/cube/1×1 subresources were exercised.
Native01 exposed BC5 SNORM endpoint promotion versus the initial ideal-only oracle. The tests-only correction accepts exact float32 SNORM8 or normative
MSB-promoted SNORM16 endpoint candidates, with no added ULP allowance; 12 positive / 6 negative controls verify the narrow policy.
Reference: [Microsoft Functional Specification](https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm), §§19.5.2/4/10/12.
Failure evidence is retained. Products were not changed to fit the measurement.
CPU known-bit integer/block fixtures are independent of production conversion; GPU validation exercises typed 2D/array/cube views and transport.
Final native UI03 PASS for real ToneMappedColor and SurfacePrimitiveIdentity outputs: one-shot Live capture, unchanged staged/mode/range controls,
hover coordinates, Fit/1:1/wheel/pan, 2px click jitter, click locking/unlocking, out-of-image rejection, channel-independent values and identity.
Light/Dark geometry and values match. Primary agent inspected all four final presented PNGs at 1491×902 / scale 1; coordinates and values are visible
at the beginning of the observed 550px preview row. Integer source is zero in the empty fixture; independent GPU patterns prove large exact values.
RHI public dependency check PASS: 16 roots / 18 headers / 26 native seams / zero errors.
Native Editor uses fully private source/resources/project/configuration; every owned host exited normally. Build, transport, numerical and actual visual
evidence are separate under the task evidence root, including validation-result.json and acceptance-report.md. Parallel baseline hashes are preserved.

## Known Follow-ups / Blockers

No blocker established. Existing unsupported MSAA/3D and packed-depth capture limitations remain outside scope.
Live binding continues through the existing Texture2D/RenderTexture/CubeMap wrappers. Direct RHIDeviceTexture imports still require the separate structured
ViewHandle binding adapter; this task does not replace that legacy Material binding contract.

## Outcomes / Resume Protocol

ACCEPTED. All requested format and pixel-pick changes are implemented and verified on current master, without commit/push or resetting parallel edits.
For follow-ups, read this record and current owning sources, inspect git status, and use fresh evidence directories. Preserve earlier failed runs and
distinguish the scoped native visual evidence from the full added-format numerical GPU coverage.
