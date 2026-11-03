# M15 validation inventory (read-only planning, 2026-11-03)

This inventory records source-reviewed commands and acceptance boundaries. It is **not execution evidence**. No build, GPU test or Editor was started by this inventory task. Sources: current README/progress/m15-closure, contracts/validation-matrix, M14 validation.md, Test/CMakeLists.txt and the named runners/analyzers/fixtures.

## Preconditions and evidence gap

- M14 repository record: D106 PASSED_KEY_CORRECTNESS, core Engine C0570352 / final C53CA00A / Editor F27DC947. The recorded checkout was `C:/Users/BoomBac/OneDrive/AiluEngine`; this checkout is `C:/Users/liusongchen_e/OneDrive/AiluEngine`. Do not assert binary/source identity from that record.
- The referenced `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M14/2026-11-02/{validation-summary.json,delivery-manifest.json,run-production.ps1}` are absent in this environment. They could not be inspected or rerun. Preserve the existing M14 status; record missing transport/raw evidence separately. New M15 tests must bind current executable, Engine DLL, source dirty patch and dependency/config hashes.
- All runtime commands below use a **fresh** task directory under `F:/AiluEngine/TestArtifacts/RHI_Rebuild/M15/`. Resolve executable paths from actual CMake outputs, not historical filenames. The normal test directory is `F:/AiluEngine/artifacts/out/test/bin/x64/debug` with the current presets, but inspect the configured cache first.
- Run GPU/Editor cases sequentially. Save command, exit code, timeout, stdout/stderr, raw native messages, hashes and protected-workspace integrity. A zero process exit alone is insufficient.
- Set process-local TEMP/TMP to a fresh F: task directory before CPU fixtures (and restore afterward): `AssetMigrationSmoke`, `PlayerBootstrapSmoke` and other older fixtures use `temp_directory_path()` internally. Run them with a working directory under F:, never the checkout.

## Build and generator

1. Inspect debug cache `CMAKE_HOME_DIRECTORY`, generator/toolset, `AILU_ENABLE_ENGINE_PROFILER=ON`, Player enabled and SDK options; retain intentional preset F: paths.
2. Static checks first: `python -B Test/CheckRhiPublicHeaders.py` and `powershell -NoProfile -File Test/CheckGfxCommandCoverage.ps1`.
3. Build only the authorized Debug preset: `cmake --build --preset build-debug`. Build relevant excluded tests with the same preset, for example `cmake --build --preset build-debug --target ailu_test_targets`. A full default build does **not** build most smoke tests: Test/CMakeLists.txt explicitly marks the group EXCLUDE_FROM_ALL.
4. Small explicit alternative: `cmake --build --preset build-debug --target Editor Player ailu_reflection_codegen RhiValidation RhiResourcePoolSmoke DescriptorLifetimeModelSmoke GfxCommandLifetimeSmoke RhiDeviceCapsSmoke RhiFormatTypesSmoke RhiLegacyFormatSmoke RhiFormatDx12Smoke RhiSamplerTypesSmoke RhiSamplerDx12Smoke RhiTextureTypesSmoke RhiTextureDx12Smoke RhiBufferTypesSmoke RhiBufferLegacySmoke RhiBufferDx12Smoke RhiViewTypesSmoke RhiViewDx12Smoke RhiBindingTypesSmoke RhiPipelineTypesSmoke RhiPipelineLegacySmoke RhiPipelineNativeSmoke RhiCommandTypesSmoke RhiStateMappingSmoke RhiCommandSyncNativeSmoke D3DDebugMessageCaptureSmoke PsoKeySmoke PsoRecipeSmoke PsoRecipeCacheSmoke PsoRuntimeLifecycleSmoke ShaderPsoIdentitySmoke AssetMigrationSmoke PlayerBootstrapSmoke`.
5. AHT normal build dependency is `ailu_reflection_codegen`, with `ailu_reflection_codegen.stamp` in the build tree. Outputs stay in source. Hash reflected source/generated files before/after; never manually patch `.gen.*`. A stamp/no-op build proves neither forced regeneration nor clean generation.
6. FINAL-02 requires a fresh isolated checkout/source snapshot including the exact M15 dirty delta, submodules and configured dependencies, plus a fresh build tree. An incremental Debug build cannot be called a clean-build PASS. Preserve the active user's checkout/cache; do not delete the normal build tree. Any isolated build must retain the `build-debug` preset policy and explicitly record source tree/build tree/artifact routing. Failure to provision this is an evidence limitation.
7. FINAL-03 also requires independent translation units for each public header. `CheckRhiPublicHeaders.py` walks transitive include dependencies; it does **not** compile each header. Compile-only CPU targets cover many public type headers, but do not claim universal standalone inclusion from the regex checker alone.

## CPU regression

Run each fixture from its own F: working directory with exit/timeout/hash capture; default timeout 90 seconds is sufficient for ordinary smoke fixtures. No-argument tests unless stated:

| Gate | Existing fixture / command |
| --- | --- |
| M0 hash/collision/key equality | `RhiResourcePoolSmoke.exe buffer-hash`, `buffer-pool`, `texture-pool` |
| M1 model | `DescriptorLifetimeModelSmoke.exe` |
| M4 packet constructors/destructors | `GfxCommandLifetimeSmoke.exe` + CheckGfxCommandCoverage |
| FMT / old texture schema | `RhiFormatTypesSmoke.exe`, `RhiLegacyFormatSmoke.exe`; latter independently creates 100 old-v3 payloads and verifies actual decoder + byte roundtrip |
| SMP/TEX/BUF/VIEW/BIND | `RhiSamplerTypesSmoke.exe`, `RhiTextureTypesSmoke.exe`, `RhiBufferTypesSmoke.exe`, `RhiBufferLegacySmoke.exe`, `RhiViewTypesSmoke.exe`, `RhiBindingTypesSmoke.exe` |
| PSO | `RunRhiPipelineCpu.ps1 -ExecutableDirectory <test-bin> -OutputDirectory <fresh-F-dir>`; runs types/legacy/key/recipe/cache/runtime and reverse-order key fixtures |
| SYNC/DEV | `RhiCommandTypesSmoke.exe`, `RhiStateMappingSmoke.exe`, `RhiDeviceCapsSmoke.exe` |
| Assets / Player boundaries | `AssetMigrationSmoke.exe record <fresh-absolute-fixture>` then `replay <same-fixture>`, `PlayerBootstrapSmoke.exe`; these are metadata/runtime-root checks, not GPU asset/Player acceptance |

ShaderPsoIdentitySmoke and the actual Editor must cover old Shader/Material publication/recompile; old texture decoder does not prove old material/scene loading. Use the actual isolated legacy scene fixture and explicitly record which existing assets were loaded. No old fixture present means that part of FINAL-04 remains unverified.

## Native resource / pipeline / queue matrix

Run each in Debug Layer and GBV modes, with fresh output per mode:

```text
RhiFormatDx12Smoke.exe --output <fresh-F-dir> [--gbv]
RhiSamplerDx12Smoke.exe --output <fresh-F-dir> --shader <absolute-Test/RhiSamplerDx12Smoke.hlsl> [--gbv]
RhiTextureDx12Smoke.exe --output <fresh-F-dir> [--gbv]
RhiBufferDx12Smoke.exe --output <fresh-F-dir> [--gbv]
RunRhiViewNative.ps1 -Executable <test-bin>/RhiViewDx12Smoke.exe -OutputDirectory <fresh-F-dir> [-EnableGBV]
RunRhiPipelineNative.ps1 -Executable <test-bin>/RhiPipelineNativeSmoke.exe -OutputDirectory <fresh-F-dir> [-EnableGBV]
RhiCommandSyncNativeSmoke.exe --output <fresh-F-dir> [--gbv]
D3DDebugMessageCaptureSmoke.exe --output <fresh-F-dir> [--gbv]
```

The native queue fixture exercises actual COPY/COMPUTE/DIRECT, UAV ordering, public attachment conversion/fallback, resolve, fence and indirect operations. Inspect capabilities/results to distinguish legacy attachment fallback from actual BeginRenderPass. Capability-only or AS allocation is not ASBuild/DispatchRays synchronization evidence. Native pipeline converter coverage and PSO CPU tests do not replace actual Material/Compute/DXR binding paths.

## Production regression (M0-M4 and modern gate families)

Invocation template:

```text
Test/RunRhiValidation.ps1 -Executable <test-bin>/RhiValidation.exe -OutputDirectory <fresh-F-dir> -Case <case> -Iterations <N> -Warmup 30 [-EnableGBV]
python -B Test/AnalyzeRhiValidation.py <output-directory>
```

Runner hard timeout is 180 seconds; preserve timeout as a failure instead of treating a killed process as PASS. It checks protected files and writes executable/Engine hashes. The analyzer dispatches many specialized cases. Inspect all produced independent analysis fields and native message completeness, including failures/warnings; do not fabricate a result for cases absent from an analyzer.

| Gate coverage | Cases / minimum substantive repetition |
| --- | --- |
| M0 submission, RG pixels, resize, fence pool | `BASE-01` N12; `RG-UAV`, `RESIZE-CHURN`, `FRAME-POOL` N12 |
| M0 historical probes | `BASE-02..05` **N1 only**, fresh processes; inspect status + finding; EXPECTED_FAIL is not M15 PASS. `BASE-06/07` retain BASELINE semantics, not lifetime correctness PASS; modern LIFE below is the correctness test. `BASE-08` N12 |
| M1 descriptor wrap / bindless / worker / ImGui | `DESC-RING`, `DESC-BINDLESS`, `DESC-WORKER`, `DESC-IMGUI` N12 |
| M2 native state oracle / RG imports | `STATE-CORRECTNESS`, `RG-IMPORT` N12; independently `AnalyzeRhiStateCorrectness.py <state-dir>` |
| M3 lifetime | `STATE-LIFETIME` **100000 Debug / 10000 GBV**, `STATE-OVERLAY`, `STATE-SUBMIT-FAILURE` N12; independent `AnalyzeRhiStateLifetime.py` / `AnalyzeRhiStateOverlay.py` |
| M4 command safety / submission exception / worker shutdown | `CMD-WORKER`, `CMD-POSTSUBMIT`, `CMD-RESIZE-STOP` N12; independent `AnalyzeRhiCommandPacket.py` |
| FMT/TEX | `FORMAT-LEGACY`, `TEXTURE-POOL`, `TEXTURE-INTEGRATION`, `TEXTURE-CPU` N12 |
| BUF | `BUFFER-READBACK` N12, `BUFFER-POOL`, `BUFFER-DYNAMIC` N12 |
| VIEW | `VIEW-INTEGRATION`, `VIEW-MIPMAP` N12 |
| BIND | `BIND-INTEGRATION`, `BIND-GRAPHICS-UAV`, `BIND-LIBRARY` N12; `AnalyzeRhiBinding.py`, `AnalyzeRhiGraphicsUav.py`, `AnalyzeRhiBindingLibrary.py` for the corresponding outputs |
| DEV/BND | `DEVICE-INTEGRATION` N12; `PIX-MULTIWINDOW` with actual capability/SDK outcome recorded |
| PSO production callers | `SKY-CUBEMAP`, `COLOR-ONLY` N12; actual Editor/ShaderPsoIdentity as separate evidence |
| RG | `RG-CONTRACT`, `BUSINESS-BRIDGE` N12 and `RG-STATIC` **1000 frames**, including its independent CSV/pixel/counter checks |

Use both Debug/GBV for substantive supported gate cases. The D033 lifetime split is already authorized: do not shorten Debug 100k, and do not rerun known 100k GBV instrument failures as a prerequisite when unchanged. AnalyzeRhiStateLifetime rejects short 12/1000 iteration substitutes. RG-STATIC1000 is a serialized pixel/lifetime stress test, not a frame-time benchmark. Review steady source identity, actual copied pixels, bounded pool/state entries, pending0 and submitted/completed fences; RSS alone does not prove or disprove a leak.

## Editor / Player / external integrations

- Create/reuse isolated scenes with `RhiValidation --case CREATE-SCENES --iterations 1 --output <fresh-fixture>` (verify resulting `RhiValidation.ailuproject`, Assets/Library/Engine before launching). Do not silently overwrite an old frozen baseline.
- `RunRhiEditorBaseline.ps1 -EditorExecutable <Editor.exe> -SceneFixtureRoot <fixture> -OutputDirectory <fresh-F-dir> -Scene EmptyEditor` and again `-Scene Baseline3D`; warmup120/samples120 default. It requires actual foreground/screenshot and normal exit. Inspect current shader/include fixture consistency (M14 previously lacked ShaderInterop.h). Current-vs-current images prove repeatability, not original M0 golden equivalence.
- `RunRhiDxrEditor.ps1 -EditorExecutable <Editor.exe> -SceneFixtureRoot <fixture> -OutputDirectory <fresh-F-dir> -NoWindowInput`, then `AnalyzeRhiDxrState.py <dir>` for actual RenderThread DXR→Compute→DXR. The same runner with `-AcceptanceClient RhiRenderGraphEditorAcceptance.mjs` plus `AnalyzeRhiRenderGraphEditor.py <dir>` covers active Fog/TAA/Bloom/ToneMapping/FinalBlit/selection outputs and restoration. Follow the render-frame-validation skill before executing visual validation.
- Multiple hidden native windows (`DEVICE-INTEGRATION`) do not prove actual Editor focus/background behavior. Record real presentation, repeated window/viewport lifecycle and clean shutdown; do not substitute process startup or capture transport.
- Build Player with Debug preset; run actual package/Player GPU startup and bounded natural exit if a valid cooked fixture exists. PlayerBootstrapSmoke proves read-only project roots only. No valid package or natural exit evidence means Player runtime acceptance remains incomplete.
- D101 permits automation capture instead of actual menu clicks. `RunRhiEditorCapture.ps1 ... -Backend PIX|RenderDoc -Trigger Automation -NoWindowInput` is transport only. PIX replay: `RunRhiPixReplay.ps1 -PixTool <tool> -CaptureFile <capture> -OutputDirectory <fresh-F-dir>` binds capture SHA and performs playback. RenderDoc requires independent replay too. Dummy/unavailable InfoQueue is **unavailable**, not zero errors; normal Debug/GBV evidence is separate.

## Preserve these boundaries in M15 summary

- D084 M11 and D090 M12 are historical **USER_RELEASED**, not unconditional measured PASS. D090 does not waive M15 real DXR correctness. Strict state analyzer requires ST-AS; unsupported hardware is a recorded key-gate limitation, not a reason to remove ST-AS or weaken analyzer expectations.
- D033: Debug100k + GBV10k lifetime has prior authorization; historical long-GBV failures/root-cause uncertainty remain.
- D036: full performance matrix/threshold FAIL is deferred; do not claim FINAL-07 performance PASS from correctness samples. Existing frozen thresholds and actual fails stay unchanged.
- D101: automation capture is valid; capture file + SHA-bound independent replay and restoration remain necessary.
- M14 optional FSR/Streamline/OIDN_GPU were OFF/Not Configured. Inspect current CMake capabilities before execution; do not introduce a new SDK integration to manufacture coverage. Unsupported/unconfigured SDK result cannot become a measured PASS.
- M14 Cloud full signal-quality gate remains FAIL for old/new, with 2110 controlled payloads previously reported identical. Preserve that acceptance boundary and missing current raw evidence. Do not weaken signal thresholds, claim quality repaired or require unrelated algorithm redesign for M15 removal.
- Existing `SummarizeRhiDevice.py` and `SummarizeRhiRenderGraph.py` have milestone-specific filenames, old defaults and historical version contracts. They are not generic M15 aggregators; build an explicit M15 evidence index instead of renaming a historical PASS. Bind every gate to selected attempt, binary/source version and independently analyzed result.
