# M13 sky_atmosphere repair — D096 / D097

2026-11-02. User authorized the proposed two-pass repair. **Sky repair correctness: PASS. M13 acceptance: still BLOCKED. M14 not started.**

## Cause and change

The procedural environment reused the main SkyAtmosphere pass for six color-only Cubemap attachments. That pass enables stencil and inherits depth
testing/writes, so rejecting the missing DSV was correct. Main SkyPass actually binds color plus depth and needs its masking behavior.

- `sky_atmosphere.hlsl` retains SkyAtmosphere at index zero and appends SkyAtmosphereCubemap with the same VSMain/PSMain, Always comparison,
  no depth writes and no Stencil declaration. The parser enables stencil whenever its key appears; `Stencil: Off` is not used.
- `CubeMapGenPass::ResolveSourcePassIndex()` selects the named pass for each recording. Both RG and legacy use the result, without caching its index
  across reloads. RG captures the value for that recorded graph.
- An unnamed custom Material may keep pass zero only if it is color-only. Invalid source states fail before recording. Image conversion is unchanged.
- Production changes touch only the Shader metadata and CommonPasses header/implementation. No Material override API, DSV, owner or global state was added.
  Main sky state and RHI attachment validation remain unchanged.

## Actual validation

Evidence: `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M13/2026-11-02/sky-cubemap-fix/`.

Final Engine SHA256: `611590035065C1A046A65596ECD4735F012AAFEA32777F964B8A45DB8813B648`.
Test/Editor DLLs match; their copied sky Shader sources match the checkout. Existing dirty work was retained; changes are uncommitted.

| Evidence | Actual result |
|---|---|
| Source metadata/route check, git diff check | PASS; original main pass/stencil preserved and both source draws use resolved index |
| `build-debug-01.log` | Full `cmake --build --preset build-debug` PASS, including Editor compile/link |
| `build-debug-fixture-03.log` | `cmake --build --preset build-debug --target RhiValidation` PASS |
| `sky-debug-03/` | 135 checks; 6 production runs; 36 faces / 180 sampled pixels; zero errors, complete InfoQueue polling |
| `sky-gbv-03/` | Same checks/runs/faces/pixels under GBV; zero errors, complete evidence |
| Independent raw CSV analysis | Each run: 36 distinct route/face groups, five interior points each, all packed RGB green `0x001e0000` |
| Workspace/process cleanup | Native protected files unchanged; Editor restored all nine; no test processes remain |
| `editor-03/` | Original sky error cleared; subsequent deferred_lighting attachment failure, exit1/no screenshot |

The fixture compiles the actual sky Shader and creates main-with-DSV and baking-without-DSV native PSOs. Main-without-DSV still rejects.
It then uses an isolated two-pass Shader with a red depth/stencil pass zero and a green named baking pass. The same CubeMapGenPass runs legacy and RG
with the named pass initially at index one, after a two-pass reorder at index zero, then with a legal unnamed color-only pass-zero fallback.
Each run poisons all six faces magenta first, preventing stale green contents from hiding skipped draws. Invalid depth/stencil sources reject at both entries.

Production DefaultHDR is R11G11B10_FLOAT. Green1 has exponent15/mantissa0 in the 11-bit green lane at bit11; the independent expected word is0x001e0000.
The oracle covers interior source pixels, not every cubemap seam or filtered output. Actual main-view masking/visual acceptance is separate.
Two-pass reordering does not prove dynamic growth of an existing Material's property-block capacity when adding new passes.

## Retained failed fixture attempts

- `build-debug-fixture-01.log`: unresolved non-exported initializer-list RenderTargetState constructor. Fixed fixture initialization using existing fields;
  no production exports changed.
- `sky-debug-02/`: real Shader/PSO checks passed, but the fixture incorrectly expected FP16 for DefaultHDR. Corrected the oracle to the source-defined packed
  RGB format; production resource format was unchanged. This failed result was not overwritten.

## Editor and remaining scope

The actual Baseline3D Editor used a fresh isolated fixture, current Shader sources and final DLL. Foreground was confirmed, process exit1/no screenshot.
Its final error is `shader=deferred_lighting pass=0 variant=19520773 colors=1 depth=0 write=true compare=7 stencil=true` and
`Enabled depth or stencil requires a depth attachment`. This is separate from the repaired sky source path.

No DeferredLighting/cloud compose changes, global stencil disable or validator weakening were made. Visible Editor acceptance, actual PIX/RenderDoc,
focus/background and supported-DXR hardware evidence remain incomplete. This repair does not close M13.
The D095 full core matrix belongs to DLL1FB0BAD4; it was not relabeled as a full rerun on61159003. Performance remains deferred under D036.

Exact commands/hashes are in runner directories, `delivery-manifest.json` and `validation-summary.json`. The new summary distinguishes
`sky_fix_correctness=PASS` from `milestone_status=BLOCKED`; the earlier M13 root summary remains unchanged.

Resume M13/T13.4 only. The next rendering investigation is deferred_lighting's attachment/sampling contract. Do not repeat the old sky diagnosis or advance to M14.
