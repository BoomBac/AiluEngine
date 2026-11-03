# M13 deferred_lighting Shader state repair — D098

2026-11-02. User authorized this Shader change. M13 remains BLOCKED; M14 not started.

## Change and source contract

Only production change: `Engine/Res/Shaders/hlsl/deferred_lighting.hlsl` adds `ZWrite: Off` and removes its Stencil declaration.
`ZTest: Always`, depth texture sampling, lighting code and variants remain unchanged. The parser treats a Stencil key as enabling stencil,
so no `Stencil: Off` key is added. Always comparison alone does not disable the default depth writes.

`DeferredLightingPass::OnRecordRenderGraph` reads depth as an SRV and binds only the color target. Its pixel shader samples depth to reconstruct
world position; that input does not require a depth attachment. Legacy Execute binds a DSV, but that binding does not establish a lighting algorithm
requirement for depth testing or writes. No RHI validation or attachment binding was weakened or changed.

## Validation

Artifacts: `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M13/2026-11-02/deferred-lighting-fix/`.

- `source-check.txt`: explicit Always/no-depth-write/no-stencil metadata and retained depth SRV sampling: PASS.
- `git diff --check` for the Shader: PASS.
- `build-debug-01.log`: complete `cmake --build --preset build-debug`: exit0, including Editor.
- `editor-01/`: isolated Baseline3D Editor, requested warmup15/samples15, Debug Layer enabled, foreground verified.
  It passed the previous deferred_lighting attachment rejection, then failed at default_ui before producing usable frames or a screenshot.
  Actual exit1, no timeout, no visual acceptance. No new GBV or numerical image result is claimed.
- `workspace-integrity.json`: all nine protected files restored. No Editor/RhiValidation test processes remain.

Source, fixture and actual Editor project Shader hashes agree:
`DB1C137B28C22B807CD0B8BD6A969F64BDD413AC4341A743AAD6B7275EA5875A`.
Engine DLL remains `611590035065C1A046A65596ECD4735F012AAFEA32777F964B8A45DB8813B648`; this change does not modify C++.
The new summary records both the Shader state check and the unsuccessful overall Editor run. Older D095/D097 evidence is unchanged.

## Remaining issue and limits

Actual subsequent error:
`shader=default_ui pass=0 variant=0 colors=1 color0=29 depth=0 write=true compare=3 stencil=false explicit=false: Enabled depth or stencil requires a depth attachment`.

This run establishes startup progress beyond the old failure, not background-mask equivalence or visual correctness after removing stencil.
Existing Renderer order draws sky after deferred lighting; no background filtering algorithm was added in this narrow change.
default_ui was not modified. Capture, actual visible behavior and supported-DXR acceptance remain outstanding; resume M13/T13.4 only.
