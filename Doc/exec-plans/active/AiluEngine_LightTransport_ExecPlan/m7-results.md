# M7 — Revised-scope final audit checkpoint

## Outcome

Subsequent support addendum: D45/D46 delivered and validated generated-environment snapshots, closing LT-L005; see [l005-results.md](l005-results.md).
That supplement includes new code and its own build/runtime evidence. The M7 audit-only/hash-reuse observations below remain the earlier checkpoint.

M7 implementation/audit deliverables are complete under D43's revised scope; **M7 is awaiting independent acceptance, and the plan remains active**.
CPU advanced glass/MNEE was explicitly excluded by the user. Existing basic StandardSurface reference support and the GPU-only MNEE implementation remain intact.
No algorithm/source/ABI changes were needed in M7. This is a capability/architecture/usage delivery, not a new full-scene or three-backend validation run.

Evidence root: `F:/AiluEngine/TestArtifacts/LightTransport_M7_20261127_01/`.
Baseline: `b1fc386c34d97d5f3a5db327aa6b3ac4a8182526` plus all preserved A/B/C/type-refactor dirty changes.

## Release and scope decisions

- D42: user releases Gate C with known limits. LT-L004 hardware, LT-L006 mirrored StandardSurface normal convention and LT-L007 incomplete full-scene/live
  acceptance remain unresolved. Neither historical failures nor NotSupported/Not Run results become Pass.
- D43: no CPU advanced glass/MNEE/manifold solver or advanced caustic parity requirement. LT-L008 records an intentional capability exclusion,
  not an implementation defect or automatic follow-up task. Existing basic rough/smooth dielectric and single-medium code is retained.
- M5 LT-001 and M6 LT-L001–007 remain Open. D42/D43 do not establish full advanced-material parity or approve the final M7 result.

## Audit findings

| Area | Finding / owning source |
| --- | --- |
| Algorithm ownership | `shared_math`, `opaque_bsdf`, `material_eval`, `light_sampling`, `environment_sampling`, `path_bsdf` and `path_integrator` own canonical resource-independent math/loop. Existing GPU files are wrappers/adapters. M3 single-surface orchestration remains an explicitly documented entry, not another MNEE solver. |
| Advanced glass | `path_tracer_manifold.hlsli` is the sole GPU manifold implementation; `path_tracer_core` retains MNEE-only light/emission MIS and after-bounce hooks. CPU has no MNEE hook/solver/settings switch. This satisfies the revised scope, without a pretend CPU implementation. |
| Pure dependencies | Direct include/declaration scan of 26 pure headers/implementations/shared files found no Renderer/Application/RHI/RenderGraph/ResourceMgr dependency or GPU buffer declarations in shared algorithms. Engine extraction adapters intentionally own asset/scene access. |
| Ownership / threading | `CpuTraceScene::Build` commits an owned candidate; geometry/material/texture vectors are copied. `CpuTransportSceneAccess` synchronously borrows a completed scene, owns emitter lookup/PMFs and copies an optional environment. Callers must keep the immutable scene alive and serialize replacement. |
| Revision / IDs | Integrators and transport access verify snapshot revision; `LoadSurface` checks revision/source index and restores original triangle attributes/IDs after BVH reordering. No cross-frame ECS/mesh/material pointer is retained by the query core. |
| Types / ABI | `ShaderInteropTypes.h` aliases actual Math/u32 types; HLSL uses native types. GPU boundary field order/layout/static assertions and entry bindings are unchanged. The earlier exact-token comparison remains recorded under the type-refactor evidence. |
| Packaging | DXC skips the C++-only type include; no additional runtime shader package header copy is needed. Actual strict-package cook/load already passed on the identical checkpoint. C++ source/SDK distribution must retain the new public header normally. |
| Macros / resources | Private include macros are cleaned up; caller-owned access macros are cleaned by each adapter. CPU algorithm tests link `Ailu::Math` without Engine DLL/device initialization; separate GPU probes own their queues/resources/fenced readbacks. No new owner, singleton, resource or shutdown path was introduced. |

Independent CPU-boundary and shader/package reviews found no concrete issue requiring a code change. Compatibility wrappers are retained because production consumers still call them;
there was no evidence supporting deletion or a broader final cleanup.

## Validation

| Check | Actual M7 result / provenance |
| --- | --- |
| `cmake --build --preset build-debug` | Pass, executed at this checkpoint; `build-debug.log` |
| Source checkpoint reuse | Pass, all 50 type-refactor source/test hashes match current files; `validation-reuse-check.json` |
| Shader input reuse | Pass, 230 HLSL input hashes match, 21 prior compile results preserved; `shader-reuse-check.json` |
| Dependency/resource declarations and manual reviews | Pass, 26 pure files plus targeted ownership/revision/hook/package review; `architecture-audit.json` |
| 13 CPU/Engine regression groups, strict package, 21 shader/consumer compiles | Reused Pass from `LightTransport_TypeMapping_20261127_01/`; not rerun under a new M7 label |
| Math/path/BSDF/advanced-path Compute | Reused Pass from that same checkpoint: 29 math records, old path/receiver cases, 24 BSDF records and 256 advanced paths; exact advanced RNG/scatter, max abs 1.192092896e-7 |
| Production HDR/guides | Historical C evidence only: five frozen-B controlled Compute cases passed; no new M7 capture |
| Supported DXR, full original scene/variant matrix and live visual review | Not Run in M7; current DXR tier0/NotSupported and existing LT-L004/LT-L007 remain explicit |
| CPU MNEE solver/parity | Out of revised scope; not implemented, not counted as a pass |

All reused reports retain their original timestamps/status, including pre-release `AwaitingAcceptance`/`m7_started=false` metadata.
Their runtime observations are reused after hash checks; current release/scope state is recorded here and in progress, not back-written into old artifacts.
M7 edits documentation only, so repeating the same numerical suite or all image captures was not justified by a new source change.

## Delivered usage / capabilities

[m7-usage-and-capabilities.md](m7-usage-and-capabilities.md) documents scene/integrator/light profile pairing, explicit failure boundaries,
headless fixed-point/path commands and an existing-API CPU call example, Surfel fill/export, GPU variants/package/numeric/production entry points,
and the process for adding shared algorithms/adapters. It distinguishes API capability, controlled fixtures and Editor-visible capabilities.
The M4 Inspector/reference workflow is not widened by M6 opt-in C++ profiles, and Deferred reconstruction remains a separate user-owned hook.

## Remaining / resume

The scoped M7 delivery is ready for review; do not mark the entire plan complete or move it to completed before independent M7 acceptance.
No new CPU advanced-glass task is required. Existing GPU defect and validation gaps remain named known items, not silently repaired or waived again.
Resume with README, progress, the revised M7 plan, this report and the usage matrix. Preserve old artifacts; use fresh F-drive subdirectories.
`validation-final.json` and `source-checkpoint.json` hold this checkpoint's summary/hashes. No background build, capture or test process remains to resume.
