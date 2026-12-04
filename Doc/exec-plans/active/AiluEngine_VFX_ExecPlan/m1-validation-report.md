# M1 validation report

Date: 2026-12-03. Gate status: PASS (Debug build and all three CPU executable gates). M2 NOT STARTED.

## Scope and provenance

Only M1: persistent VFX asset/codec, deterministic device-independent CPU simulation, production Registry authoring and undo/save integration.
M2 scene/render/playback, preview/capture and human UI are not implemented or accepted here.

- Worktree: `F:/AiluEngine/Worktrees/vfx-m1`; branch: `codex/vfx-m1-isolated`.
- HEAD: `0ea5818bdf559c62a5545e2455f509ec3288d8da` plus the preserved pre-existing dirty baseline.
- Build: `E:/AiluEngineIsolated/vfx-m1/build/debug`; outputs: `E:/AiluEngineIsolated/vfx-m1/artifacts`.
- Evidence: `F:/AiluEngine/TestArtifacts/VFX/M1-20261203`.
- The local preset path overrides, dependency junctions and pre-existing user changes are excluded from the task-only review patch.

The initial branch was created in the shared checkout, which did not isolate files and disrupted the other session's CMake/reflection build.
VFX inputs/integration were backed up, moved to this physical worktree and withdrawn from the shared source. A late simulator write was also
backed up and removed; agents are now finished. The other session subsequently reported its main checkout build-05 and required tests passed.
No main branch/index lock cleanup, dirty baseline reset, merge or push belongs to this task.

## Build procedure and retained failures

Commands run with the isolated worktree as cwd:

```text
cmake --preset debug -DFETCHCONTENT_SOURCE_DIR_AILU_FREETYPE=F:/AiluEngine/build/debug/_deps/ailu_freetype-src
cmake --build --preset build-debug --target Engine Editor Player VfxCodecSmoke VfxSimulationSmoke VfxAuthoringSmoke --parallel 2
cmake --build --preset build-debug --target VfxAuthoringSmoke --parallel 2
```

Compiler concurrency limited with `_CL_=/MP2`; MSBuild node reuse disabled. All retries use the normal preset and existing incremental outputs.

| Evidence | Result | Finding / correction |
|---|---|---|
| configure-01.log | FAIL | Empty worktree submodule directories. Reuse existing SDK sources through isolated junctions; no SDK mutation. |
| configure-02.log | PASS | Isolated source/output roots and CPU/Lua dependencies configured. |
| build-01.log | FAIL | VfxTypes missing Math aliases; single schema token exceeded MSVC literal size. Include ALMath and concatenate raw fragments. |
| build-02.log | FAIL | Engine linked; Editor RapidJSON array lifetime/Insert and const inspect mismatch fixed. |
| build-03.log | PASS | All six targets compile/link; Player document-manifest import check passed. |
| build-04.log | PASS | All six targets after runtime fixes; generated and runtime DLL copies updated. |
| build-05.log | PASS | Authoring smoke only; fixture supplies the typed manifest node expected by the production collector. |

Generated VfxAsset reflection files are produced by the normal AiluHeadTool workflow, never hand edited.
The published schema declares Draft 4 to match RapidJSON; positive bounds use minimum + boolean exclusiveMinimum.

## Executable acceptance

Runner: `F:/AiluEngine/TestArtifacts/VFX/M1-20261203/run-cpu-smokes.py`.
Each run uses a fresh evidence directory; authoring receives its own empty project root. No Editor window or graphics device is launched.

| Executable | Gate | Coverage |
|---|---|---|
| VfxCodecSmoke | PASS, 108 checks | Strict fields/types/bounds/backend/GUIDs, unchanged output on failure, canonical roundtrip, machine schema accepted/rejected inputs. |
| VfxSimulationSmoke | PASS | Rate/burst/loop boundaries, deterministic independent instances/emitters, controls/prewarm/budgets, shapes/forces/curves/transforms, dense storage pressure. |
| VfxAuthoringSmoke | PASS | Real list_methods/Registry create/inspect/describe/validate/patch/save, permissions, atomic failures, snapshot immutability, dual revisions, history, collections and dependency closure. |

Retained initial runtime evidence:

- `run-01/results.json`: codec failed canonical schema acceptance. Root cause: Draft4 ignores const, making resource reference oneOf branches overlap. Replaced const with enum, added UUID patterns, and converted remaining tuple keywords to Draft4 items/additionalItems. Schema pointer/keyword diagnostics and empty/malformed/valid reference cases added; run-03 codec PASS (108 checks).
- `run-02/results.json`: simulation exit `0xC0000005`; `run-02/simulation-cdb.log` shows shutdown Allocator::PrintLeaks accessed missing LogMgr. Fixed the test harness to initialize logger before allocator and shut it down last.
- Authoring run-02 passed the production create/permission/revision/history/save/reload path, then failed add collection operation because omitted IDs were rejected. Fixed engine-generated default IDs for new emitter/renderer objects; explicit duplicate IDs remain invalid.
- Final source review fixed newborn age being advanced twice; strict zero-time and intra-step burst regressions now check exact remaining-step age.

- `run-04/results.json`: codec/simulation PASS; Authoring dependency collector fixture failed because it omitted node._type. Production callers supply a typed manifest node. Fixed fixture only, preserving independent Header-empty body reference oracle.
- `run-05/results.json`: all three executables exit 0. Fresh project fixture under `run-05/authoring-fixture`; `VfxAuthoringSmoke-report.json` contains actual describe + inspect responses; `project/Assets/Vfx/RegistrySmoke.alasset` is the saved two-emitter asset with stable IDs, curves/gradient and registered material reference.

Final command (cwd is the isolated worktree):

```text
python F:/AiluEngine/TestArtifacts/VFX/M1-20261203/run-cpu-smokes.py run-05
```

The runner executes the three E-drive Debug executables with cwd `run-05`, passing `run-05/authoring-fixture` to Authoring.
stdout/stderr, exact argv/cwd, exit codes and executable SHA256 are retained. `runtime-dll-hashes.json` verifies identical Engine DLLs at the Engine,
Editor, Player and test destinations; all equal `361f6c72162b2ef99dfc06c5f8d275a75004da6aac41f0b6009337c31a6b78c6`.

Simulation reports particle stride 64 B, reserve 32768 B and peak 512 for the 512-capacity shape fixture. The separate pressure test runs 300 fixed
steps at 30000 births/s with capacity 8192 (524288 reserved particle payload bytes), verifies >80000 births and >70000 deaths, exact lifetime
accounting and unchanged reserve. Static hot-loop review finds no per-particle allocation/virtual calls; these checks do not measure FPS.

## Deliberate policies and limits

- World velocity uses the birth transform's full linear part then normalizes to preserve speed. Nonuniform scale may turn oblique directions.
  World size remains authored size; Local sample size follows current scale. Inputs are finite affine transforms.
- Private age is double precision. Reserved dense arrays use existing kScene tagged allocation; reported allocated_bytes covers particle reserve only.
- Renderer descriptors are authorable; executable renderer capability is empty. Unsupported GPU/mesh/trail inputs fail explicitly.
- Mixed Scene/asset transactions are advertised unsupported; individual patches use one existing IEditorCommand with atomic publication.
- Document-compatible Cook and body dependency collection are integrated; packaging/runtime rendering and visual/performance acceptance are outside M1.
- Determinism is same build/platform within test tolerances; pressure validation is not an FPS benchmark.

## Review artifact

Task-only `vfx-m1.patch`, `vfx-m1-stat.txt` and `vfx-m1-manifest.json` are exported under the evidence `review` directory. Handwritten diff whitespace checks pass; generator output remains unedited.
The baseline was reconstructed in private Git indexes; this never writes the shared checkout's historical index.lock or stages unrelated work.
