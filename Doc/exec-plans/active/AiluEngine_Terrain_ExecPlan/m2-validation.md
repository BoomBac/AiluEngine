# M2 — Raster and collision acceptance

## Result and boundary

PASS / STOP. All M2 acceptance criteria are satisfied within the supported scope below. User authorization is M2 only. M3–M6 are not started.
Baseline is M1 checkpoint `b75e6844255aa9ec9e32dc47fcca3fbb9276faa6` on `codex/terrain-m1`.
All M2 builds, logs, fixtures and captures are under `F:/AiluEngine/TestArtifacts/Terrain/M2/20261205-01/`.
The original streaming worktree and M1 sealed evidence remain unchanged.

## Implementation

- Immutable CPU source remains authoritative. Scene extraction records full Scene/Entity identity, exact snapshot, translated bounds,
  previous translation, source revision and instance epoch. Renderer owns versioned uploads/LOD and independent view packets.
- A shared procedural 16-cell grid uses CPU projected-error selection, complete cover/balance before culling and coarse-neighbor edge interpolation.
  Native RG passes write ordinary GBuffer/depth, independent shadow views, motion, Editor ID/selection and LitWireframe.
- Four fixed PBR layers use real texture bindings and cell-centered weights. Height stays R32_FLOAT in metres.
- Physics owns one static compound per terrain instance, with 129-square Jolt HeightField tiles, candidate installation at structural sync,
  exact-source tile reuse, measured quantization rejection and observable requested/applied revisions.
- Read-only `render.terrain_status` and native Player probe expose actual renderer/physics states. They do not imply synchronous publication.
- Terrain has an implicit typed on-demand native Shader dependency, so CPU loading stays graphics-free and strict packages cook the real shader.
- Editor pick readback validates the full Entity recorded with the ID buffer, including generation and Scene lifetime.

## Acceptance matrix

| ID | Evidence | Status |
|---|---|---|
| A1 | Final TerrainLodSmoke 4,727 checks: full cover, balance, bounds/cull, rectangular forest, perspective/orthographic and seams | PASS |
| A2 | Final GPU production/finest: 68,972 interior pixels, zero holes, all depth residuals within tolerance; CPU all edge cases; three near wireframe images inspected | PASS |
| A3 | Final GPU nine camera/probe frames plus flat/plane/saddle switch: independent canonical depth and four-layer color/roughness; real Mesh/shadow depth and images | PASS |
| A4 | Final GPU view IDs, camera/object motion and offscreen shadows; final Editor picking, Scene/Game/TAA and independent Play camera evidence | PASS |
| A5 | Final actual SDK 1,534 checks, height error 0.0000152588m, seam error 0.0000133514m; sphere/capsule crossing trajectory and owner contacts | PASS |
| A6 | Final GPU publish/shared/disable/remove/scene switch; physics tile reuse, retained failure, clone/lifetime; actual Editor Play/Stop and retirement joins | PASS |
| A7 | Final GPU GBV 133 frames/errors0; Picking86/errors0; Editor394/errors0; retirement40/errors0; related old native regressions passed | PASS |
| A8 | Debug all targets and paired suite passed; strict 101-asset/484-file package and actual Terrain Player passed; source-project-hidden non-terrain package passed | PASS |

## Native and image evidence

`gpu-final-02/result.json` is a complete 4,482-check native pass. `NativeValidation.json` reports real GBV and full lifecycle completion,
133 frames, zero errors and 269 warnings; warnings are retained, not claimed absent. Shader-cache/pipeline-library cache misses and sampler warnings are not hidden.

- Camera0/1/probe each have three consecutive frames with separate view IDs and native GBuffer/depth/final captures.
- Production vs finest: `lod-seam-analysis.json`, 68,972/68,972 matching interior pixels, maximum raw depth residual `7.77356e-7`.
- Instance translation: 196/196 independent motion samples match, all nonzero, maximum residual `2.5332e-7`.
  Three moving-camera frames each have 196/196 matching nonzero samples, maximum residual `4.76837e-7`.
- Last directional cascade: 700/713 canonical shadow samples match, including 292 outside the consumer frustum.
  Disabling the terrain removes measured depth/shadow regions while the foreground Mesh retains its depth.
- Variants switch: 162/162 canonical depth and four-layer material samples match; maximum depth residual `4.10364e-9`.
- Visual inspection of final GPU near-shadow Final confirms real sphere/capsule shadows on terrain and foreground geometry;
  the variants Final shows three separate surfaces, and probe GBuffer shows four pure layers and their authored transition.

Capture completion, numerical checks and image inspection are separate evidence. The distant finest wireframe is subpixel-dense;
it is not used to claim a visibly resolved mesh. Supplemental near production wireframes at frames 74/75/76 show visible triangle grids over a continuous surface.
The camera is approximately `(481..483,100,580)`, looking down; instance error threshold is temporarily 0.1 then restored to 2.
The independent CPU selector records six visible LOD2 patches with six seam flags; this is explicitly not a GPU patch-list readback.
Thin depth-tested raster lines may be fragmented at this scale; the absence of geometric holes is established separately by raw depth and edge oracles.

Final Editor picking is `editor-picking-final-01`: 86 frames, normal exit0, no native errors, GBV errors0. It rejects pending reads after scene switch and
same-index generation reuse, then verifies ordinary Mesh occlusion. Final Editor lifecycle is `editor-ipc-final-03`: 394 frames, normal exit0,
GBV errors0, native errors0 and unchanged source fixture/binary hashes. Scene53/Game272 and TAA camera poses at frames127/171/216 were visually inspected.
The latter show stable images after stepped camera moves and settling; they do not prove all rapid continuous-motion ghosting cases.
See `editor-ipc-final-03/image-inspection.json` for hashes, actual frames, image statistics and scope.

Final Terrain Player is `player-final-03/result.json`, paired with `package-final-03/build-report.json` and
`terrain-delivery-final-acceptance.json`. Both terrain instances report the exact CPU hash `2b6bde823491ebc6`, ready/applied/recorded revision1,
64 collision tiles and stable ordinary falling bodies. Two production captures, normal exit0, no native errors and unchanged package bytes are verified.
The generic run guard retains exact path/SHA pins for three observed MacType DLLs; no wildcard module exemption is used.

`nonterrain-final-01/result-04.json` proves the complementary startup path: 91-asset/459-file strict package, no TerrainAsset or native Terrain Shader,
the dedicated source project physically moved away, normal Player startup/captures/exit, no native errors and empty terrain status. Its frozen F engine
resource copy excludes only the native Terrain Shader identity and retains original interop headers. This is a test fixture, not a production packager change.

## Failure and repair history

- Build01 failed in TerrainRenderer's public header because the Vector container include was missing. Build02 then exposed test-only
  Texture/Mesh/Frame naming collisions. Both were corrected; build03 passed ALL_BUILD, M2 targets and `package_player`.
- Physics01 assumed a freely rotating capsule stayed upright. The corrected oracle computes its actual orientation support and records
  every step's bottom clearance; it still requires seam travel and bounded penetration. Physics02 passed, including no SDK errors/allocations.
- GPU01 incorrectly requested Camera DepthCopy/Motion for the probe purpose; RG rejected read-before-write. The test now captures its actual
  GBuffer DSV and omits unavailable probe motion. No RG validator or production feature was weakened.
- GPU02 had no shadow casters: fixture Tag mask 1 did not intersect harness ShadowCaster mask 2. The fixture and harness now use the actual
  Editor/Player ShadowCaster bit 65536, retain the production layer filter and use unchanged shadow numerical tolerances. GPU03 passed.
- Picking01's native test passed, but two plugin manifests failed containment because isolated bin junctions resolved outside their manifest
  directory. For isolated validation, complete plugin source roots are temporarily junctioned to the same F root as their physical bin;
  original source directories were retained and then restored with all 20 tracked plugin files byte-identical. Manifest rules and plugin autoload stay intact.
  The temporary layout and restoration are recorded in `baseline/plugin-runtime-layout*.json`; local bin output junctions still point to the isolated F outputs.
- Editor IPC initially timed out before first Present; bootstrap inventory now has a separate bounded 60-second read-only budget.
  A native ViewCapture has no RG capture manifest; its actual returned files/frame are verified instead. Existing native DDS depth encoding
  failed and is preserved; PNG depth encoding is also unsupported. Editor transport reports that limitation explicitly; GPU native raw depth remains the numerical gate.
- First real Player run passed identity, exact terrain versions, 64 tiles, falling bodies, capture and normal exit, but reported four errors:
  RenderDefaults eagerly loaded two unused legacy demo texture manifests absent from the strict package. The legacy feature is inactive and
  has no consumers of these loads; only those eager loads/pins are removed. Authored assets and reflected legacy settings are preserved.
- AHT review found an extra namespace in RenderingData generated output from a newly added inline forward namespace. The forward declaration
  is moved into TerrainRuntime's existing namespace; normal build06 codegen restored the prior generated enum declaration without manual edits.
- Final source review moved the optional Terrain Shader demand out of Renderer construction and into preparation of a valid Terrain instance.
  GPU final explicitly checks the shader is not hydrated by Renderer construction. A dedicated strict non-terrain package with no TerrainAsset
  or native Terrain Shader subsequently starts/captures/exits with its source project moved away, without missing-asset errors.
- The additional old retirement smoke initially expired its deliberately blocked callback before invoking retirement: EndFrame drained startup
  shader notifications and synchronously waited for that blocked work. Diagnostics showed the world stayed alive (`1 -> 1`, retire about 0.13ms).
  The frozen M1 Engine reproduced the same failure. The test now processes startup notifications before submitting blocked work and distinguishes
  world release from callback timeout; the original retire/read/production-Render-join assertions remain intact. Only the test is rebuilt in build07/08.
  Final M2 passes 10 runtime plus 10 temporary retirements, 40 GBV frames/errors0, all SDK allocations/errors zero after shutdown.
  The same corrected test passes 2+2 against frozen M1; neither production lifetime nor the timeout was relaxed.
- The first final Editor lifecycle scenario passed, but its top-level input guard correctly caught a concurrent GPU run changing only
  `Library/PSO/recipes.bin`. That failed summary is preserved. The final rerun starts after the GPU owner exits and passes the original strict input guard;
  no cache filter or authored-input assertion was weakened.
- Final seal review found that a signature-only per-view history survived missing terrain draw frames. Build09 records both signature and frame;
  re-enable and same-full-Entity component removal/re-addition invalidate history, while continuous translation keeps real motion.
  The exact same new harness with the frozen pre-fix Engine `fdbba25d...` fails the targeted re-enable assertion in
  `gpu-history-before-fix-01/result.json`. Build09 passes that case, removal/re-addition and every original pixel/motion/physics check.
  Both executions use the same test EXE; exact binary hashes are recorded in `history-repro-inputs.json`.

## Scope and limits

Deferred lit camera, Editor Scene/Game and reflection-probe raster are supported. Probe has actual GBuffer/depth, without Camera Motion/DepthCopy.
Path tracing, GI/ray geometry, voxel debug and pure wireframe are explicitly unsupported; LitWireframe is a raster overlay.
Production selection remains CPU based. Fixed finest LOD is diagnostic only. No GPU quadtree, editor sculpting or M3 authoring API is included.
Source publication is exercised by native code through existing AssetEditor; this is not a claim that later authoring/Undo workflows exist.

The normal 1024m physics fixture meets the 2cm target. The construction limit is measured 9.5mm per tile vertex and is not an arbitrary-height-range guarantee.
Player's capsule check is a conservative radius clearance/stability proof; exact rotated support/seam motion is measured in the actual SDK smoke.
Package verification and runtime are separate, and no OS-level denial of all authoring sources is claimed.

## Reproduction and final seal

Use this worktree's isolated presets and `cmake --build --preset build-debug`. Runtime tasks require fresh F directories.
Build09 is the final production build (`ALL_BUILD terrain_m2_acceptance_targets package_player`). Build07/08 rebuilt only the retirement test.
Final Engine SHA256 is `c14125a6fae63a128018343048bbb5a1125abdb2def4e4289796471176a723bb` in test, Editor and official suite.
Official Debug suite ID is `0ca7ca2fcf2794b101dbb1fae9c9c278eb162a1fa3aa7ec355352493037d367c`.
Final CPU/SDK regressions, GPU, Editor lifecycle, strict Terrain/non-terrain packages and actual Players use this exact Engine.
Picking86 and retirement10+10 reuse the successful frozen `fdbba25d...` runs: build09 changes only Terrain motion-history validity,
not ID drawing/readback or the non-terrain retirement path. Their original identities remain in the evidence; they are not claimed as c141 binary runs.
The executable build identity retains baseline `b75e6844` plus dirty=true; the final source manifest, not a rebuilt post-commit binary, seals this checkpoint.
Detailed commands/configurations and exact source/binary SHA256 are recorded in the final machine receipt under the artifact root.
`m2-final-acceptance.json` aggregates the gates and their original identities. `sealed-final-01/` preserves matching native binaries,
the official runtime suite, changed source files and the full relevant-source SHA256 manifest. Environment presets remain local and uncommitted.
Current evidence is retained even when a later successful run supersedes it; no failure directory is overwritten.
