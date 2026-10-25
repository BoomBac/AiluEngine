# M1 validation report — 2026-10-25

Status: **PASSED**. Implementation commit: `ec39307ebee5d8947ab23a57d295d38d5ccdacb5`.
Scope is M1 only. M2–M4 are not implemented.

## Requirements audit

| Gate | Result | Direct evidence |
|---|---|---|
| KEY-01 | PASS | Original-HEAD source/native-field audit, Debug/Release baseline builds, isolated replay of all six named rendering categories, startup/create/hit/miss/skip measurements below |
| KEY-02 | PASS | Standalone PsoKeySmoke, two independent forward/reverse registration-order processes in each configuration; complete canonical output identical |
| KEY-03 | PASS | 24 distinct RT format descriptors, active RTV slots/count mutations, no registration index in the canonical type; registry capacity rejected explicitly rather than wrapping |
| KEY-04 | PASS | Actual compile/artifact load/successful and failed reload/pass reorder; same Shader ID receives a new content key; old snapshot/metadata remain valid; real preview changes red to blue |
| KEY-05 | PASS | Every mutable canonical native field tested independently, all eight blend/RT slots and both stencil faces; Debug upload reconstructs effective native fields and checks complete bytes/key |
| KEY-06 | PASS | Actual GPU raster/readback: list→strip→list has white counts 496/1024/496; independent stencil seed with engine ref 1→2→1 gives 0/1024/0; same native PSO identity |
| KEY-07 | PASS | Request key exists before upload, does not change after upload; duplicate insertion retains the published pointer; a forced full-description collision is rejected |
| KEY-08 | PASS | Before/after Deferred, Compute, ordinary/wireframe preview and actual same-Shader hot reload captures are identical; AlphaTest/Depth-only/motion DDS identical; zero DX12 Error/Corruption and recording-path skips |
| KEY-09 | PASS | Final full Debug/Release builds, five CPU tests and full native GPU smoke in both configurations; final Editor regressions in both configurations |

Golden schema-1 descriptor: 494 bytes, key `612b79e2b981d16eb44f5bc44077d482`.
Independent BigInteger FNV calculation agrees. The CPU target does not load Engine or require a GPU.

The field matrix covers stage/root/binding digests and stage-presence flags; every input-element field and count;
alpha coverage/independent blending and all blend fields in every slot; all raster fields; depth/stencil masks,
functions and operations on both faces; sample mask/count/quality, strip-cut, topology type, RTV count/formats,
DSV format, node mask and flags. HS/DS/stream output remain explicitly absent/zero. Current native MSAA is 1/0.
Driver CachedPSO is not semantic identity. Inactive formats/stages and signed zero normalize; nonfinite floats,
invalid counts and semantic NUL are rejected. Unsupported engine converter fields were not silently enabled.

## Final commands and logs

All local logs below are in `TestArtifacts/pso-cache/m1/` (ignored).

| Command | Exit | Final log |
|---|---:|---|
| `cmake --build --preset build-debug` | 0 | t15-acceptance-build-debug.log |
| `cmake --build --preset build-release` | 0 | t15-acceptance-build-release.log |
| `cmake --build --preset build-debug --target PsoKeySmoke ShaderPsoIdentitySmoke ShaderCookSmoke MaterialShaderLifetimeSmoke D3DDepthStencilSmoke MotionVectorGpuAcceptance` | 0 | t15-acceptance-tests-build-debug.log |
| Same five CPU/native targets with `build-release` | 0 | t15-acceptance-tests-build-release.log |
| Five corresponding CPU exe, Debug and Release | all 0 | t15-acceptance-{debug,release}-{target}.log |
| `PsoKeySmoke.exe` and `PsoKeySmoke.exe --reverse`, separate processes, both configurations | all 0 | t15-final-golden-{debug,release}-{forward,reverse}.log |
| `ShaderPsoIdentitySmoke.exe <project.json> <unique-output>` in both configurations | 0 / 0 | t15-acceptance-{debug,release}-native.log |
| Editor scene / Compute / preview batch cases, final Debug before/after and final Release | all 0 | process-result.json and report.json in the run directories below |
| Original and final `MotionVectorGpuAcceptance.exe <project.json> <output> <isolated-config.json> rg_alpha_texture` | 0 / 0 | Alpha process-result.json/process.log below |
| `git diff --check` | 0 | final review |

Editor arguments: `--batch --graphics offscreen --render-size 640x360 --timeout-seconds 180 --report <run>/report.json`,
with `--run-tests Rendering.OffscreenSceneCapture`, `Rendering.PsoComputeCapture`, or `Rendering.Pso*PreviewCapture`.
The latter runs ordinary preview, wireframe preview and same-Shader red→blue reload with pixel assertions.
Compute captures the actual `SSAO Final` R32F output as `dds_native`.

Native GPU smoke additionally covers root-byte identity/pool reuse, a changed Camera b3 root and valid native PSO,
binding ABI mutations, concurrent immutable snapshot readers, rollback, parent links and two-pass reorder.
Both configurations pass with Debug Layer enabled. Expected invalid HLSL is a negative test, not a GPU error.

## Original-HEAD replay

Before implementation is `0df855395bdf0ee7175a0c0e92b283c42741ed27` in detached worktree
`F:/AiluEngine/pso-m1-baseline-source`, with separate `pso-m1-baseline-build` and `pso-m1-baseline-artifacts` roots.
Only identical test fixtures, batch diagnostics and corrected *observational* hit/miss accounting were overlaid.
No new key, snapshot, native-root-pool or command-state implementation was copied into the before engine.
Dependencies/resources use junctions to the unchanged originals; original directories remain as `*Tracked`.
`t15-baseline-overlay.patch`, `RunReplay.ps1` and `AnalyzeReplay.ps1` preserve the local replay recipe.

Final roots (each beside its actual executable):

- Before Editor: `F:/AiluEngine/pso-m1-baseline-artifacts/out/editor/bin/x64/debug/PsoM1AcceptanceReplay-20261025/`
- After Debug Editor: `F:/AiluEngine/artifacts/out/editor/bin/x64/debug/PsoM1AcceptanceReplay-20261025/`
- After Release Editor: `F:/AiluEngine/artifacts/out/editor/bin/x64/release/PsoM1AcceptanceReplay-20261025/`
- Before Alpha: `F:/AiluEngine/pso-m1-baseline-artifacts/out/test/bin/x64/debug/PsoM1AlphaReplay-20261025/`
- After Alpha: `F:/AiluEngine/artifacts/out/test/bin/x64/debug/PsoM1AcceptanceAlpha-20261025/`
- Final native smoke: `F:/AiluEngine/artifacts/out/test/bin/x64/{debug,release}/PsoM1AcceptanceNative-20261025/`

The input project is cloned Assets/Config/empty.json from the preserved T1.1 fixture. No test state is saved.
Every compared FinalBlit, SSAO DDS, ordinary/wireframe preview, red/blue reload PNG and Alpha/depth/motion DDS
has identical before/after bytes. Release scene/Compute/preview cases also all pass.

### Observed counters and timing

| Case | Native graphics creates before→after | Ready/miss before→after | Recording skips / DX12 errors |
|---|---:|---:|---|
| Deferred/Opaque | 186→153 | 1244/15→1069/14 | 0 / 0 both |
| SSAO Compute | 188→153 | 629/14→541/14 | 0 / 0 both |
| Ordinary + wireframe + reload preview | 196→159 | 1733/17→1645/17 | 0 / 0 both |
| AlphaTest + Depth-only + motion | 182→151 | 2030/12→2030/12 | 0 / 0 both |

Each run satisfies ready hits + misses = lookups. Misses include successful synchronous creation.
M1 has no Pending state. The skip count covers the DX12 recorded-draw path, not intentional scene culling.
Capture completion frame counts vary, so totals from different frame counts are not treated as throughput comparisons.
Alpha has 179 frame samples on both sides, 2042 draws/lookups and 1272 dispatches on each side.

| Case | Application initialize before→after (ms) | First nonzero-draw submission before→after (approx ms) |
|---|---:|---:|
| Deferred/Opaque | 20751.0026→19557.0175 | 21926→20681 |
| SSAO Compute | 14176.2567→14060.0097 | 15162→15015 |
| Preview group | 14183.7726→13928.9979 | 15216→15039 |

Application initialization uses a monotonic timer around the complete `app.Initialize`; first submission uses process
start plus frame log timestamps, with 1000 ms resolution. Process wall times are retained separately in JSON.
These are individual observations with different source/cache roots, not a statistical startup-speed claim.
Original cold DXR starts took 585600 ms (Editor) and 651026 ms (Alpha); warm runs must not be compared as cold speedups.
`EditorApp::Initialize/GetElapsedSinceLastMark` measured only a tail segment and was discarded as startup evidence.

Authoritative summaries: t15-acceptance-replay-summary.json, t15-acceptance-alpha-metrics.json,
t15-acceptance-alpha-comparison.json and t15-acceptance-alpha-analysis.json.

## Numeric/visual analysis and limits

- SSAO: native R32F, 320×180, finite in [0,1], min 0.7599905133, max 1, mean 0.9989959611;
  1986 non-unit pixels. Before/after DDS identical.
- Alpha: 320×180; covered/moving pixels 1922, bbox (143,59)..(173,120), consistent with half-texture clipping;
  motion outside coverage 0; maximum depth change 0. R32F depth and RGBA16F motion are decoded by their actual FOURCC.
- Dynamic raster: direct 96×64 readback, independent stencil oracle and the counts in KEY-06; PNG/PPM retained.
- Captured sphere, wireframe sphere, red→blue preview and baseline scene images were inspected.

Source inspection, both builds, automated CPU/GPU tests, capture transport and numeric/image analysis pass.
These are fixed offscreen captures. Continuous temporal sweeps and live interactive UI acceptance were not performed
and are not claimed. No M1 criterion requires a temporal feature or manual UI workflow.

## Decisions and follow-ups

- The native root-signature pool now hashes actual serialized bytes with PsoKey and compares full bytes on hits.
  Legacy Artifact `_root_signature_hash` can no longer select a native object; `.ashader` versions are unchanged.
- Shader::Bind no longer writes shared legacy topology while recording; actual IA state belongs to each context.
  No internal consumer of the old GetTopology recording side effect remains.
- Early fixture/build failures are retained in progress.md: PDB sharing violation, unsupported R32F PNG encoding,
  Camera cbuffer initially assigned b0 instead of the source-defined b3, and overly strict HDR preview PNG threshold.
  All were corrected and the final commands above pass. Existing allocator/type leak warnings are baseline findings.
- Published PSOs/immutable shader snapshots remain owned until manager shutdown. Same-key producer coordination,
  fence retirement, async states, driver library and recipe work remain M2–M4; none is claimed complete here.

The complete PSO ExecPlan remains active because later milestones are unfinished. This requested M1 goal stops here.
