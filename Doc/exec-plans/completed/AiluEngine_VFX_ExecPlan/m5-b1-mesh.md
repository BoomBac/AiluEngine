# M5 B1 — Mesh output

## Purpose / Scope / Non-goals

Independently accept Mesh asset/schema → runtime/render → GUI/Agent/Preview. This is B1 only; the original M5 checklist is unchanged.
No Trail, child events, typed parameters/Lua, T1–T7/A–B, Release performance or final Player package acceptance is claimed by this batch.

## Architecture Constraints / Baseline / Relevant Files

Existing dirty `codex/vfx-m4` worktree at `c8fcde32b8116a4b1dc1b70ee9de954b07d67875`, including uncommitted accepted M4.
Baseline files/hashes/status: `F:/AiluEngine/TestArtifacts/VFX/M5-20261207-mesh-01/baseline*`.
Relevant files: VfxTypes/Codec/System, VfxRenderData/Pass, existing vfx_particle.hlsl, VfxAuthoring/VfxAssetEditor/VfxPreview,
AssetHandlers/BuildAssetGraph and focused Vfx*Smoke fixtures. Generated sources and Engine/Ext were not edited.

## Target Outcome / Implementation

- Mesh GUID, explicit submesh 0 default, nonnegative scale, XYZ Euler degrees, world/velocity alignment in one typed canonical description/schema.
  Legacy documents omit additive fields and retain defaults. Nonmesh outputs reject nondefault Mesh fields.
- Particle size `(x,y)` maps to mesh `(x,y,x)`, then scale; particle Z spin, fixed XYZ rotation, then alignment. Velocity aligns +Y; zero speed uses world axes.
- Owner-thread resolves pinned Mesh snapshots. One emitter packet stores particles once and exposes multiple outputs; Views never simulate.
  One indexed instanced draw per Mesh output reuses native VB/IB version/fence lifetime; graph declares vertex-buffer reads.
- Off-center submesh bounds use Mesh's overall+submesh layout. Preview auto-fit includes actual scaled Mesh bounds; Create resolves resources in frontend upload.
  Business Update still only queues Preview work. Camera setters only borrow already resolved Mesh snapshots.
- Unlit transparent alpha/additive/premultiplied mesh passes; private Material instances, matching vertex semantic/type and exact per-material constant checks.
  No inherited mesh material, shared Material writes, lit/shadow/GBuffer/RT participation, new RHI API or per-particle objects/draws.
- GUI typed Mesh picker/output/alignment/numeric controls use existing styles/drafts and shared Authoring/CommandManager. Three dependency collectors agree:
  publication, saved Header and independent build-body decode.

## Milestones / Current Milestone / Progress

B1 **PASS_FUNCTIONAL** (2026-12-07). M5 **IN_PROGRESS**, not accepted. B2 finite Trail is next; B3–B5 remain pending.

## Validation

All paths below are relative to `F:/AiluEngine/TestArtifacts/VFX/M5-20261207-mesh-01/`.

| Layer | Evidence / result |
|---|---|
| Source/schema | diff --check PASS; canonical schema parses; `schema-source.json`; baseline comparison/review manifest |
| Debug | build02/03/04 exit0 using only `cmake --build --preset build-debug`; Editor/Player and selected smoke targets; build04 only adds lifetime test |
| Codec | `cpu-01/VfxCodecSmoke.log`, PASS182; legacy defaults, roundtrip/schema/range/NaN/invalid fields |
| Shared simulation | `cpu-01/VfxSimulationSmoke.log`, mesh-only PASS; local/world90 steps complete samples, RNG/accounting/capacity equal |
| Packet ownership | `cpu-01/VfxRenderDataSmoke.log`, PASS; two outputs one copied particle list, no View advance, immutable old packet |
| Registry/dependencies | `cpu-02/result.json`, exit0; actual CPU durable Mesh source, registry/atomic rejection/revisions/Undo/Redo/save/reload and all3 dependency paths |
| DX12 raw pixels | `gpu-01/VfxRenderSmoke-report.json`, PASS21 captures, debug-layer native errors0; blends/HDR/transforms/zero/parallel velocity/missing/submesh/UV rejection/3instances/nonzero base/composition/multi-View |
| Mesh release | `gpu-lifetime-01/VfxRenderSmoke-report.json`, PASS2 captures, native errors0; producer release keeps Mesh alive; graph destruction releases Mesh; GPU readback wait completed |
| Dark/Light production controls | `runtime-01/gui-02/report.json`, `runtime-light-01/gui-light-01/report.json`, PASS; synthetic production callbacks, canonical Agent parity and persistence |
| Full Preview | `preview-06/result.json`, PASS; real GUI/Agent samples at tick29; Agent0.2/0.5/1s PNGs and GUI Capture |
| Large Mesh AutoFit | `preview-08-large-autofit/result.json`, `preview-light-01/result.json`, PASS; scale10/5/20, actual geometry pixels and margins on all4 edges |
| Theme output | `two-theme-preview-pixels.json`: whole GUI511×380 and Agent256² RGBA max delta0, no crop/mask/rescale |
| Process cleanup | Both own hidden Editors exit0 in runtime launch receipts; only exact owned PID/exe/HWND received WM_CLOSE |

Pixel inspection: original3-instance RGB capture and normal-size GUI/Agent cube captures were opened by the implementing agent. These are functional
geometry/transport checks, not an artistic-quality score. Preview image equality does not certify every UI control color/state or physical input.
The actual public Registry/Preview/Capture path produced persisted assets, samples, versioned manifests and real PNGs; no GUI-only asset write path.

## Decision Log / Surprises & Discoveries

- Mesh has per-submesh AABBs after the overall AABB; raw GetBoundBox(submesh) would be wrong. Use submesh+1.
- Runtime fullscreen `s_quad` has no asset GUID; GUI uses registered cube. CPU fixture needs real durable geometry: empty Mesh cannot pass candidate serialization.
- Custom Mesh vertex inputs and new16/16/4byte per-material constants are checked before draw. Malformed custom-constant rejection has source review,
  not a separately executed malicious-shader test. No-UV rejection has real DX12 evidence.

## Failures and resolution

- build01 failed only on new test helper Body→Value explicit conversions; fixed, later builds pass.
- cpu-01 authoring failed empty Mesh candidate serialization; replaced with CPU triangle submeshes and a real .almesh sidecar, cpu-02 passes.
- gui-01 failed the fixture assumption that fullscreen quad is registered; changed to registered cube, final Dark/Light pass.
- preview01–05 are driver failures: wrong camera enum, no-change Patch (including f64 vs canonical f32 comparison), wrong helper return nesting.
  Driver corrected from actual schema/RPC values; no renderer changes were made in response.
- preview07 waited after setting an unchanged Seek text; driver now triggers an actual0→0.5 change, preview08 passes. Earlier evidence remains intact.
- GUI startup debug logs include general cache/sampler warnings; native zero-error claims above are scoped to the dedicated GPU test receipts.
  Reflection metadata allocation warnings at Editor shutdown are not treated as a new VFX leak without an owning reproduction.

## Known Follow-ups / Outcomes / Resume Protocol

M5 gates remain: finite Trail/motion, parameters+Lua, child events/owner/budgets/cycle checks, T1–T7 and3 independent controlled A/B,
CPU stress/reload/release/Player package closure and future GPU note. Debug Player compilation is not package/gameplay acceptance.
Release/Development performance remains UNVERIFIED under current Debug-only rule. No non-Debug preset used.
Read README/progress/original M5/current batches; inspect current diff before proceeding to B2. Do not reset, commit, push or merge.
