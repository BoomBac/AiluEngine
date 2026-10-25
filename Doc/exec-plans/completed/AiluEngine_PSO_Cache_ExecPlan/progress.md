# PSO Cache / Artifact ExecPlan — Progress

 > 唯一执行状态。2026-10-26：M1 / T1.1–T1.5、M2 / T2.1–T2.5、M3 / T3.1–T3.5 已完成并验收 PASSED；M4 已按用户授权开始，T4.1/T4.2/T4.3/T4.4 已完成，M4 仍 IN_PROGRESS。

## Current Milestone

- Milestone: `M4 — PSO Recipe Artifact, Auto Prewarm & Package`
- Status: `BLOCKED_BY_EXTERNAL_EVIDENCE`
- Current task: `T4.5 final Outcome/Acceptance audit; external evidence gates blocked`
- Last completed task: `T4.5 package Recipe invalidation fix and Player retest`
- Archive note: `2026-10-27 用户明确授权归档；M4 未通过的 REC-08/REC-09/REC-10 保留为 BLOCKED/DEFERRED，不宣称阶段完成`
- Branch: `master`；M1 implementation commit: `ec39307ebee5d8947ab23a57d295d38d5ccdacb5`；base HEAD: `0df855395bdf0ee7175a0c0e92b283c42741ed27`。
- Working HEAD at T4.1 start: `92b468ea5555eef4e0320f3312c36c3ac4a49cae`；本轮未创建 commit。启动前已有多处用户/前序任务 dirty changes，本轮仅追加下方 ledger 中的文件。
- RHI ExecPlan：M0/T0.1 TODO，无重叠未提交源码；当前不是 blocker。
- Windows 10.0.26220；RTX 5070 / 32.0.16.1742；SDK 10.0.26100.0；VS2026 / MSVC 14.52.37025。
- Test runner：standalone smoke（Test/CMakeLists.txt 未注册 CTest）；PsoKeySmoke/PsoRecipeSmoke/PsoRecipeCacheSmoke 为 CPU smoke，T4.2 另有 Debug Editor offscreen capture。
- Active process/session: NONE。所有本轮启动的 build/test/Editor 句柄均已终止并领取退出码。

## Progress

| Stage | Subtasks | Status | Gate / evidence |
|---|---|---|---|
| M1 Key | T1.1–T1.5 DONE | PASSED | KEY-01..09 PASS；m1-validation-report.md；implementation ec39307e |
| M2 Runtime | T2.1–T2.5 | PASSED | RUN-01..RUN-10 PASS；Debug/Release build、CPU、DX12 GPU、Editor preview 与 shutdown evidence 已记录 |
| M3 Driver | T3.1..T3.5 | PASSED | LIB-01..LIB-09 PASS；M3 acceptance criteria complete；M4 remains locked |
| M4 Recipe | T4.1/T4.2/T4.3/T4.4 DONE; T4.5 IN_PROGRESS | IN_PROGRESS | REC-01/02 PASS；REC-03 PASS；REC-04 exercised path PASS；REC-05 fingerprint stale PASS；REC-06 bounded budget PASS；REC-07 package smoke PASS；REC-08 strict environment SKIP (current runtime reports one GPU)；REC-09 no-Recipe Preview and strict no-Recipe package normal shutdown PASS, pre-Shader-catalog legacy package remains partial；REC-10 current Debug/Release build, CPU smoke, final capture and fair M1/M4 image comparison PASS, performance remains descriptive and interactive shutdown partial；T4.5 stats/warm/no-Recipe partial PASS；interactive legacy Player WM_CLOSE NOT RUN |

### Subtask Ledger

| Date | Task | Changed files | Result | Evidence | Next |
|---|---|---|---|---|---|
| 2026-10-25 | T1.1 | Test/ShaderCookSmoke.cpp；artifact ignore；audit/progress | Audit DONE；Debug/Release build + 3 CPU smoke PASS；两组 offscreen capture PASS；场景矩阵仍有缺口 | TestArtifacts/pso-cache/m1/；Editor 旁 baseline 目录 | T1.2 |
| 2026-10-25 | T1.2 | Engine/Inc/Render/PsoKey.h；Engine/Src/Render/PsoKey.cpp；Test/PsoKeySmoke.cpp；Test/CMakeLists.txt；Doc/architecture/rhi-dx12.md | CPU canonical descriptor/key DONE；Debug full build + Debug/Release PsoKeySmoke PASS | t12-*.log | T1.3 |
| 2026-10-25 | T2.1–T2.2 | Engine/Inc/Render/GraphicsPipelineStateObject.h；Engine/Src/Render/GraphicsPipelineStateObject.cpp；Test/PsoRuntimeLifecycleSmoke.cpp；Test/CMakeLists.txt；TestArtifacts/pso-cache/m2/ownership.md | State/Entry/single-flight and strong recording ownership implemented；CPU lifecycle PASS；GPU fixture run blocked at Shader.cpp:40 | run-runtime-lifecycle-smoke.log；run-pso-key-smoke.log；run-identity-cpu.log；full build-debug exit 0 | Continue M2 GPU/lifetime acceptance; M3 locked |
| 2026-10-26 | T2.1–T2.5 | Engine/Inc/Render/GraphicsPipelineStateObject.h；Engine/Src/Render/GraphicsPipelineStateObject.cpp；Engine/Src/Framework/Common/Application.cpp；Editor/Src/EditorMain.cpp；Test/PsoRuntimeLifecycleSmoke.cpp；Test/ShaderPsoIdentitySmoke.cpp；Test/CMakeLists.txt；TestArtifacts/pso-cache/m2/ownership.md | Runtime registry, explicit completion, strong recording ownership, revision retention, diagnostics counters and explicit relocated resource-root fixture implemented；all M2 acceptance PASS | M2 final ledger below；run-identity-gpu-f-engine-res-cache-local7.log；run-identity-gpu-release-engine-res3.log；editor-preview reports | M3 remains locked; do not start it in this turn |
| 2026-10-26 | T3.1–T3.5 | Engine/Inc/RHI/DX12/D3DPipelineCache.h；Engine/Src/RHI/DX12/D3DPipelineCache.cpp；Engine/Inc/RHI/DX12/D3DContext.h；Engine/Src/RHI/DX12/D3DContext.cpp；Engine/Src/RHI/DX12/D3DGraphicsPipelineState.cpp；Engine/Src/RHI/DX12/D3DShader.cpp；Doc/architecture/rhi-dx12.md | Shared machine-local DX12 Pipeline Library implemented for Graphics/Compute; capability/header/checksum validation, atomic persistence, telemetry and native fallback verified | `m3-pso-cold2-report.json` / `m3-pso-compute-report.json` / `m3-pso-corrupt2-report.json` / `m3-pso-metadata-report.json` / Release `m3-pso-release-compute-report.json`; `FileAppender_log.txt` summaries; Debug/Release builds exit 0 | M4 remains locked; warm restore is driver-invalidated on this machine |
| 2026-10-26 | T3.5 completion | Engine/Src/RHI/DX12/D3DPipelineCache.cpp；Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Concurrent `Flush`/`Store` and disk-write-failure acceptance completed; transient Windows atomic-replace access denial receives bounded retry, persistent failure still preserves the previous cache | `F:\AiluEngine\TestArtifacts\pso-cache\m3\m3-completion-stress-20261026-retry\` (`status=passed`, `store_errors=0`); `F:\AiluEngine\TestArtifacts\pso-cache\m3\m3-completion-write-failure-final\` (`write_failure_preserved_previous_cache=true`); Debug full build and Release Engine build exit 0 | M3 PASSED; M4 remains locked until next milestone is explicitly started |
| 2026-10-26 | T4.1 | Engine/Inc/Render/PsoRecipeArtifact.h；Engine/Src/Render/PsoRecipeArtifact.cpp；Test/PsoRecipeSmoke.cpp；Test/CMakeLists.txt；Doc/architecture/rhi-dx12.md | CPU-only Recipe schema/serializer implemented；logical Shader/pass-or-kernel identity、variant keywords、Artifact fingerprint/revision、canonical state、diagnostic PsoKey and usage metadata are explicitly bounded and serialized；duplicate/insertion-order normalization is deterministic | `cmake --build --preset build-debug --target PsoRecipeSmoke PsoKeySmoke` exit 0；`PsoRecipeSmoke.exe` exit 0；`PsoKeySmoke.exe` exit 0；full `cmake --build --preset build-debug` exit 0；logs `F:\AiluEngine\TestArtifacts\pso-cache\m4\t41-recipe-cpu\` | T4.1 DONE；T4.2 remains locked until explicitly started |
| 2026-10-26 | T4.2 | Engine/Inc/Render/PsoRecipeCache.h；Engine/Src/Render/PsoRecipeCache.cpp；Engine/Inc/Render/GraphicsPipelineStateObject.h；Engine/Src/Render/GraphicsPipelineStateObject.cpp；Engine/Src/RHI/DX12/D3DGraphicsPipelineState.cpp；Engine/Src/RHI/DX12/D3DShader.cpp；Engine/Inc/Framework/Common/ResourceMgr.h；Test/PsoRecipeCacheSmoke.cpp；Test/CMakeLists.txt；Doc/architecture/rhi-dx12.md | Runtime capture is memory-only and deduplicated by logical/state/Artifact identity；Graphics captures after Ready publish and Compute captures after both native compile and Artifact hydrate success；close/explicit Flush writes bounded Recipe data via `.tmp` + atomic replacement | `cmake --build --preset build-debug` exit 0；focused `PsoRecipeSmoke/PsoKeySmoke/PsoRecipeCacheSmoke` builds and exits 0；Debug Editor offscreen report `status=passed`, 27 frames/26 GPU frames；read-only inspect exit 0: 242 records = 153 Graphics + 89 Compute, logical URI checks PASS；corrected Recipe 118621 bytes, no published `.tmp` | T4.2 DONE；T4.3 remains locked until explicitly started |
| 2026-10-26 | T4.3 | Engine/Inc/Render/GraphicsPipelineStateObject.h；Engine/Src/Render/GraphicsPipelineStateObject.cpp；Engine/Src/RHI/DX12/D3DGraphicsPipelineState.cpp；Engine/Src/RHI/DX12/D3DShader.cpp；Engine/Inc/Render/PsoKey.h；Engine/Src/Render/PsoKey.cpp；Engine/Inc/Render/Shader.h；Engine/Src/Render/Shader.cpp；Engine/Inc/Framework/Common/EngineConfig.h；Editor/EngineConfig.json；generated EngineConfig reflection；Test/PsoKeySmoke.cpp；Test/PsoRecipeCacheSmoke.cpp；Doc/architecture/rhi-dx12.md | Startup loads Recipe after ResourceMgr Shader jobs complete; logical AssetPath refs are resolved/loaded synchronously through ResourceMgr; graphics state is decoded and rebuilt through current Shader snapshots; Compute variants compile through the existing Shader path; stale refs are skipped without forcing persisted PsoKey; manager-owned bounded prewarm uses the existing M2 path and records ready/stale/failed stats; configuration switches are reflected and persisted | Final `cmake --build --preset build-debug` exit 0；`PsoKeySmoke`, `PsoRecipeSmoke`, `PsoRecipeCacheSmoke` exit 0；final cold capture report PASS, 25 frames/24 GPU, Recipe inspect PASS with 236 records = 152 Graphics + 84 Compute and asset URIs；final warm Editor report PASS, 25 frames/24 GPU, log `RecipePrewarm seen=237 queued=64 loaded=10 ready=10 stale=54 failed=0`; evidence `F:\AiluEngine\TestArtifacts\pso-cache\m4\t43-uri-fix\` and `t43-final-tests\` | T4.3 DONE for the current synchronous M2 path; T4.4 remains locked |
| 2026-10-26 | T4.4 | Engine/Inc/BuildPipeline/PackageManifest.h；Engine/Src/BuildPipeline/PackageManifest.cpp；Test/PackageBuilderSmoke.cpp；Doc/architecture/rhi-dx12.md；Doc/architecture/asset-system.md | Added optional versioned `psoRecipe` Manifest section with file checksum and record count; PackageBuilder reads and reserializes CPU-only Recipe data, stages it under `Data/Project/PSO/recipes.bin`, and filters strict-package records absent from the cooked Shader catalog with precise warnings; missing/corrupt optional Recipe does not fail a package | `cmake --build --preset build-debug --target PackageBuilderSmoke` exit 0；`PackageBuilderSmoke` exit 0；full `cmake --build --preset build-debug` exit 0；evidence `F:\AiluEngine\TestArtifacts\pso-cache\m4\t44-package-smoke\package-builder.log` | T4.4 DONE for optional Recipe package flow; T4.5 remains IN_PROGRESS |
| 2026-10-26 | T4.5 (partial) | Engine/Inc/Render/RenderingStates.h；Engine/Src/RHI/DX12/D3DContext.cpp；Editor/Src/Widgets/EditorLayer.cpp；Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Separated actual PSO draw skips from cache misses; added cumulative Runtime/Recipe metrics to batch frame logs and Editor stats; verified warm Recipe and true no-Recipe/no-capture offscreen paths | Full `cmake --build --preset build-debug` exit 0；warm report 25/24 frames, no-Recipe report 23/22 frames; both `pso_draw_skipped=0`; evidence `F:\AiluEngine\TestArtifacts\pso-cache\m4\t45-stats-warm\` and `t45-stats-no-recipe-final2\` | T4.5 remains IN_PROGRESS; hot reload/Preview/Release/Player/budget stress gates remain |
| 2026-10-26 | T4.5 REC-05 | Engine/Inc/Render/Shader.h；Engine/Inc/RHI/DX12/D3DShader.h；Engine/Src/RHI/DX12/D3DShader.cpp；Engine/Src/Render/GraphicsPipelineStateObject.cpp；Test/PsoRecipeCacheSmoke.cpp；Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Compute prewarm now recomputes the hydrated DX12 artifact fingerprint from root-signature blob, bytecode and thread-group size, and classifies a mismatched Recipe as stale before accepting it | Full `cmake --build --preset build-debug` exit 0；mutated Recipe tool reported `compute=84`；mutated offscreen report passed 27/26 frames with `recipe_seen=237 queued=64 ready=1 stale=63 failed=0` and `pso_draw_skipped=0`；restored warm report passed 23/22 frames with `ready=10 stale=54 failed=0` and `pso_draw_skipped=0`；evidence `F:\AiluEngine\TestArtifacts\pso-cache\m4\t46-rec5\` | REC-05 PASS；T4.5 remains IN_PROGRESS |
| 2026-10-26 | T4.5 REC-06 | Test/PsoRecipeCacheSmoke.cpp；Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Added a CPU-only fixture generator for 1000 Recipe records and verified the existing bounded prewarm path keeps the configured serialized budget | `PsoRecipeCacheSmoke --inflate` reported `records=1000`; CPU regression smoke PASS；full `cmake --build --preset build-debug` exit 0；offscreen report passed 23/22 frames with `recipe_seen=1000 recipe_queued=64 recipe_ready=10 recipe_stale=54 recipe_failed=0`, `native_create_total=153`, `pso_draw_skipped=0`; `MaxConcurrentPrewarm=1`; evidence `F:\AiluEngine\TestArtifacts\pso-cache\m4\t46-rec6\` | REC-06 bounded-budget PASS；parallel `>1` remains intentionally unclaimed per D033；T4.5 remains IN_PROGRESS |
| 2026-10-26 | T4.5 REC-09 partial | Existing Editor preview retry path；Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Verified one-shot Material Preview works without a Recipe file or Recipe capture; runtime falls back to on-demand PSO creation and does not publish an empty target | Latest Debug build reused from REC-06；offscreen report `Rendering.PsoPreviewCapture` passed with 18/18 frames；capture manifest completed one 256x256 PNG；visual inspection found a non-empty sphere；logs had `recipe_seen=0` and `pso_draw_skipped=0`；evidence `F:\AiluEngine\TestArtifacts\pso-cache\m4\t47-rec9\preview-no-recipe\` | REC-09 no-Recipe Preview PASS；legacy-package compatibility remains NOT RUN；T4.5 remains IN_PROGRESS |
| 2026-10-26 | T4.5 REC-10 partial | Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Revalidated the current-source Release build; Release runtime was attempted with isolated dependency/resource roots but rejected as acceptance evidence because the existing dirty `StandardPBR.alasset` is empty and the overlay runs still had missing source/include or DXC errors | `cmake --build --preset build-release` exit 0；checkout-root runtime failed before report with invalid asset header；an overlay report passed 23/22 frames but its Release log contained DXC errors and `recipe_ready=0`；final overlay retry exited `2170` without a report；all test Recipe/config inputs restored；evidence `F:\AiluEngine\TestArtifacts\pso-cache\m4\t48-rec10\` | REC-10 Release build PASS；Release runtime/Debug Layer acceptance remains NOT RUN |
| 2026-10-26 | T4.5 REC-09 legacy partial | No production source change；Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Copied an existing package without `Data/Project/PSO/recipes.bin` and launched the current Debug Player; the Player loaded `project://scene/empty.almap` successfully, but remained in finalization with no log progress for more than three minutes and was terminated. A second isolated copy with `isMultiThreadRender=false` reproduced the same no-normal-exit behavior after command-buffer expansion/DX12 warnings | Package copies and logs under `F:\AiluEngine\TestArtifacts\pso-cache\m4\t49-rec9\legacy-player\` and `legacy-player-mt-off\`; startup reached `Player startup scene loaded` after about 76 seconds; both processes were terminated without a normal exit code | REC-09 legacy startup partial PASS；normal shutdown/complete Player acceptance remains NOT RUN；needs separate Player shutdown investigation |
| 2026-10-27 | T4.5 REC-09 shutdown ownership partial | Player/Src/PlayerApp.cpp；Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Removed duplicate Player-side render-thread stop/GPU wait so `Application::Finalize()` remains the single shutdown owner; current Debug Player target and full Debug build both pass. A no-Recipe Player window reached startup and was observed as `AiluEngine -mt`, but Computer Use close approval was denied, so graceful WM_CLOSE/exit remains unverified | `cmake --build --preset build-debug --target Player` exit 0；full `cmake --build --preset build-debug` exit 0；package `F:\AiluEngine\TestArtifacts\pso-cache\m4\t49-rec9\legacy-player-fix\`；forced cleanup only after UI close could not be authorized | Shutdown ownership fix built；REC-09 normal Player exit remains NOT RUN |
| 2026-10-27 | T4.5 REC-05 valid mutation rerun | Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Replayed the same 1000-record fixture with all 84 Compute artifacts mutated, then compared it with the original fixture. Both Debug offscreen runs passed 250/249 frames and drained the full queue; original ended at `seen=1000 queued=1000 ready=234 stale=766 failed=0`, mutated at `seen=1000 queued=1000 ready=150 stale=850 failed=0`; both had `pso_draw_skipped=0`. The 84-record ready-to-stale delta matches the intended Compute mutation, so REC-05 is current and independently reproduced | `PsoRecipeCacheSmoke --mutate-artifact` reported `compute=84`; `--inflate` reported `records=1000`; `F:\AiluEngine\TestArtifacts\pso-cache\m4\t50-rec5-rerun\budget-mutated\scene-report.json` and `budget-original\scene-report.json`; target build and full `cmake --build --preset build-debug` exit 0 | REC-05 valid mutation evidence complete；M4 remains IN_PROGRESS |
| 2026-10-27 | T4.5 REC-09 strict no-Recipe package shutdown | Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Rebuilt `ShaderPackageGpuAcceptance` from the current checkout and ran it from an isolated copy of the strict package with no `psoRecipe` section. The current Engine DLL and test executable were placed inside the package so package-relative `player.json` resolution and DLL loading were unambiguous. The test exited 0 after Player initialization, two FinalBlit PNGs, zero runtime ShaderArtifact compiles, and explicit `app.Finalize()` normal shutdown | `cmake --build --preset build-debug --target ShaderPackageGpuAcceptance` exit 0；`F:\AiluEngine\TestArtifacts\pso-cache\m4\t51-rec9-gpu\stdout-final.log` reports PASS；`package\M52Capture\session_1\capture.json` completed 2 contiguous 1600x900 frames (`engine_frame=4,5`)；log has no D3D12 ERROR/CORRUPTION, pipeline-library `errors=0`, and DXGI live-object `messages=0`; one PNG was visually inspected and non-empty；shutdown still reports 22 allocator leaks as a separate existing diagnostic | REC-09 strict no-Recipe package normal shutdown PASS；interactive `PlayerMain` WM_CLOSE and pre-Shader-catalog legacy package remain unverified；M4 remains IN_PROGRESS |
| 2026-10-27 | T4.5 REC-10 current-source build/smoke regression | Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Rebuilt the current source in both configurations and reran the M4 CPU coverage. Debug full build passed; Release full build first hit the known F: build-tree permission failure during CMake regeneration, then the same command passed with escalation. Fresh Debug and Release `PsoRecipeSmoke`, `PsoRecipeCacheSmoke`, and `PackageBuilderSmoke` all exited 0. An old Debug PackageBuilderSmoke binary initially failed before main with an entry-point error; rebuilding all three Debug smoke targets against the current Engine DLL resolved it, so the stale binary result is not counted | `cmake --build --preset build-debug` exit 0；`cmake --build --preset build-release` exit 1 (sandbox F: permission) then exit 0 (escalated)；Debug smoke target build exit 0；Release smoke target build exit 0；six fresh smoke exits 0 | REC-10 Debug/Release build and CPU smoke coverage current-source PASS；runtime/Frame Debugger/performance comparison gates remain open；M4 remains IN_PROGRESS |
| 2026-10-27 | T4.5 REC-10 final same-size M4 capture | Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Ran the current Debug Editor against the external empty scene at the required 640x360 size. Offscreen transport passed 23 CPU / 22 GPU frames; FinalBlit capture completed at `engine_frame=9`. The final frame was visually inspected and non-empty. The current log ended with `recipe_seen=237 queued=92 ready=91 stale=1 failed=0 pso_draw_skipped=0`, and the DX12 pipeline library shutdown summary had `errors=0` and `store_errors=0` | `F:\AiluEngine\TestArtifacts\pso-cache\m4\t52-rec10-final-640\scene-report.json` exit 0；`graph_capture\session_1\capture.json` completed 1 contiguous 640x360 PNG；current Debug build from the preceding REC-10 row；historical M1 before/after PNGs are absent, so no image-equivalence or causal performance claim is made | Current M4 final capture PASS；M1 baseline comparison remains NOT RUN due missing historical input；M4 remains IN_PROGRESS |
| 2026-10-27 | T4.5 REC-08 environment gate audit | Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Audited the current runtime capability rather than treating the single-GPU machine as a cross-driver test. The current Debug offscreen report explicitly records `gpu_device_count=1`; no second GPU/driver is available in this environment. The system-level video-controller query was access-denied and is not used as evidence. No cross-GPU functional claim is made | `F:\AiluEngine\TestArtifacts\pso-cache\m4\t52-rec10-final-640\scene-report.json` capabilities (`gpu_device_count=1`, `window_bound=false`, `frame_count=23`, `gpu_frame_count=22`)；no second-device run | REC-08 strict SKIP due environment；requires another GPU/Driver host to promote to PASS；M4 remains IN_PROGRESS |
| 2026-10-27 | T4.5 REC-09 Player WM_CLOSE permission revalidation | Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Launched the current Debug `Player.exe` from the isolated strict no-Recipe package twice in bounded attempts. Computer Use inventory returned two `AiluEngine -mt` windows, but state capture was rejected with `Computer Use was not approved to use player`; no WM_CLOSE could be sent. Both test PIDs were then force-cleaned as owned processes. Startup logs reached packaged shader/PSO initialization and `Player startup scene loaded` in the first attempt, but no normal-shutdown marker exists, so this remains unverified | Package `F:\AiluEngine\TestArtifacts\pso-cache\m4\t51-rec9-gpu\package\`；owned PIDs `57640` and `182064`；Computer Use error text；`FileAppender_log.txt` preserved; no exit/Finalize PASS | REC-09 interactive Player WM_CLOSE remains NOT RUN；forced cleanup is not acceptance evidence；M4 remains IN_PROGRESS |
| 2026-10-27 | T4.5 REC-10 fair M1/M4 same-resource comparison | Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Rebuilt the recorded M1 commit `ec39307e` in an isolated source/artifact tree, restored its external FBX SDK dependency, and captured the same external `empty.json` at 640x360. The current M4 Editor was then run with `--engine-res-root` pointing to the same M1 `Engine/Res`; both captures completed at `engine_frame=9` with 25 CPU / 24 GPU frames. PNG SHA-256 is identical; changed pixels, RGB RMS, MAE, P99 and max channel error are all zero. The initial comparison against the dirty current Engine/Res was rejected because `StandardPBR.alasset` is 0 bytes in the checkout versus 7111 bytes in the M1 source | Isolated M1 configure exit 0；M1 Editor build exit 0；M1 report `F:\AiluEngine\TestArtifacts\pso-cache\m4\t53-m1-baseline\run-original-640\scene-report.json` exit 0；fair M4 report `F:\AiluEngine\TestArtifacts\pso-cache\m4\t54-m4-same-res-640\scene-report.json` exit 0；analysis `m1-m4-same-resource-comparison.json`；both PNG hash `6B3159FC9A8F70070C734F2B72AE10C231B3B297E86AA2344971A6C905E841E8` | REC-10 same-resource image equivalence PASS；performance remains descriptive because Driver/cache history differs；M4 remains IN_PROGRESS |
| 2026-10-27 | T4.5 REC-10 reverse-order warm paired replay | Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Replayed M1 then M4 again with the same Engine/Res root, scene and 640x360 input after the driver cache was warm. M1 report passed 27/26 frames and M4 passed 25/24; RayTraceGI startup samples were 2396.9659 ms and 3250.7503 ms respectively. Both runs had no draw skip/error evidence, but the order-dependent result confirms this is a warm/cache-history control, not a causal cold-start speedup | `F:\AiluEngine\TestArtifacts\pso-cache\m4\t55-m1-warm-640\scene-report.json`；`F:\AiluEngine\TestArtifacts\pso-cache\m4\t56-m4-warm-640\scene-report.json`；old/current `FileAppender_log.txt` RayTraceGI lines；external Recipe restored to SHA-256 `3ABB908A...B005A` | REC-10 paired warm control measured；performance remains descriptive；M4 remains IN_PROGRESS |
| 2026-10-27 | T4.5 REC-10 cache-root audit | Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Source audit confirms the application-owned Pipeline Library path is `${Application::GetAppCachePath()}/pso/dx12/<adapter>/pipeline_library.bin`; Debug with the D3D12 debug layer intentionally uses an in-process library and does not persist it, while packaged Player configures a separate user cache root. A fresh app cache can therefore isolate AiluEngine's own library, but it cannot reset the machine/driver cache safely; no additional timing result is promoted to causal performance evidence | `Engine/Src/RHI/DX12/D3DPipelineCache.cpp:122-139`；`Engine/Src/RHI/DX12/D3DContext.cpp:1068-1070`；`Player/Src/PlayerApp.cpp:126` | Performance comparison remains descriptive；REC-10 and M4 remain IN_PROGRESS |
| 2026-10-27 | T4.5 REC-09 PlayerMain natural lifecycle timeout | Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Started the current packaged `Player.exe` from a fresh copy of the strict no-Recipe package. The real `PlayerMain` path completed `RenderPipelineConstruct` in 8601.575 ms, opened `project://scene/empty.almap`, and reached `SceneTickAndCamera` at 28573.3064 ms; it then remained CPU-active without a natural process exit, Finalize marker, or further log progress for 370 seconds. The owned PID was force-cleaned after the bounded timeout; this is startup success plus lifecycle-timeout evidence, not normal-shutdown acceptance | `F:\AiluEngine\TestArtifacts\pso-cache\m4\t57-player-main-norecipe\FileAppender_log.txt`；PID `167156`；`Player/Src/PlayerMain.cpp:5-10`；log lines 493/514; no `D3D12 ERROR`/`CORRUPTION` matches in the retained log | REC-09 PlayerMain startup PASS；natural exit/WM_CLOSE remains NOT RUN and M4 remains IN_PROGRESS |
| 2026-10-27 | T4.5 REC-09 PlayerMain lifecycle diagnosis; candidate fix rejected | Player/Src/PlayerApp.cpp；Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Tested the hypothesis that Player must stop the RenderThread before unregistering/destroying `RenderPipeline`. A temporary `SetMultiThreadRendering(false)` call was rebuilt and exercised in a fresh package (`t59`), but the run reached the scene and remained active with no `Exit RenderThread`/Finalize evidence. A separate fresh copy with `_enable_pix=false` (`t60`) reached the scene at 30193.7609 ms and still timed out after 376 seconds, so PIX alone is not the trigger. The temporary source change was reverted; the actual cold RenderThread/PSO path remains unresolved | `cmake --build --preset build-debug --target Player` exit 0；full `cmake --build --preset build-debug` exit 0；final-state `PsoRecipeSmoke` and `PsoRecipeCacheSmoke` exit 0；`F:\AiluEngine\TestArtifacts\pso-cache\m4\t59-player-shutdown-fix\package\FileAppender_log.txt`；`F:\AiluEngine\TestArtifacts\pso-cache\m4\t60-player-pix-off\package\FileAppender_log.txt`；owned PIDs `29888`/`64204` force-cleaned after bounded timeouts | Candidate fix rejected and reverted；REC-09 natural Player exit remains NOT RUN；M4 remains IN_PROGRESS |

| 2026-10-27 | T4.5 REC-09 strict no-Recipe current-source acceptance rerun | Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Rebuilt `ShaderPackageGpuAcceptance` against the restored current source and ran it from a fresh copy of the strict package with no `psoRecipe` section. The independent acceptance executable completed Player initialization, two FinalBlit PNGs, zero runtime ShaderArtifact compiles, and explicit normal shutdown. The retained package log has no D3D12 ERROR/CORRUPTION, Pipeline Library `errors=0`/`store_errors=0`, and DXGI live-object `messages=0`; this validates the package acceptance boundary but does not replace standalone `PlayerMain` lifecycle evidence | `cmake --build --preset build-debug --target ShaderPackageGpuAcceptance` exit 0；`F:\AiluEngine\TestArtifacts\pso-cache\m4\t61-rec9-gpu-final\package\ShaderPackageGpuAcceptance.exe` exit 0；`M52Capture/session_1/capture.json` completed 2 PNGs；`FileAppender_log.txt` lines 493, 540-544 | REC-09 strict no-Recipe acceptance PASS for this executable；standalone PlayerMain cold lifecycle remains unverified；M4 remains IN_PROGRESS |

| 2026-10-27 | T4.5 REC-10 current-source Release offscreen runtime capture | Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Rebuilt the current-source Release Editor target and ran a fresh isolated Release batch against the external `empty.json`, fixed M1 `Engine/Res` root, and 640x360 offscreen capture. The run exited 0 with 21 CPU / 20 GPU frames and one completed FinalBlit PNG. Release startup took 217328.9318 ms; the log records four Recipe canonical-mismatch stale warnings, but `recipe_failed=0`, `pso_draw_skipped=0`, no D3D12 ERROR/CORRUPTION, `Exit RenderThread`, Pipeline Library errors/store_errors=0, and DXGI live-object messages=0. The stale records remain visible and are not treated as a clean Recipe-prewarm result | `cmake --build --preset build-release --target Editor` exit 0；`F:\AiluEngine\TestArtifacts\pso-cache\m4\t65-rec10-release-current\package\scene-report.json` exit 0；`graph_capture/session_1/capture.json` completed 640x360 FinalBlit；`FileAppender_log.txt` lines 104-108, 607 summaries, 643, 403, 1354 | REC-10 Release runtime/render/shutdown evidence PASS with explicit stale diagnostics；M4 remains IN_PROGRESS |

| 2026-10-27 | T4.5 REC-10 Release test side-effect restoration | Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | The Release batch rewrote the external project's Recipe during shutdown; this was detected by final hash audit and restored from the verified `t50-rec5-rerun` backup. Final external Recipe SHA-256 is `3ABB908A8FB99F9433218AC7DE0D79F7BADDDE846C4F40A2B21D1D62020B005A`; no Editor/Player processes remain | `Get-FileHash` before/after；restored source `F:\AiluEngine\TestArtifacts\pso-cache\m4\t50-rec5-rerun\recipes.bin` | Test artifact state restored; M4 remains IN_PROGRESS |

| 2026-10-27 | T4.5 REC-10 Frame Debugger coverage audit | Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Audited the existing M4 capture evidence against the explicit Frame Debugger requirement. `graph_capture/session_1/capture.json`, FrameCaptureService metadata and RenderThread PsoValidation logs prove the bottom-layer frame capture/metadata transport and final image path; source inspection confirms `FrameDebuggerWindow` separately builds the event tree, binding tables and UI tabs. No independent UI interaction run opened that window and verified those widgets, so the evidence is intentionally kept below full Frame Debugger UI acceptance | `F:\AiluEngine\TestArtifacts\pso-cache\m4\t65-rec10-release-current\package\graph_capture\session_1\capture.json`；`Engine/Src/Render/FrameDebugger/`；`Editor/Src/Widgets/FrameDebuggerWindow.cpp` | Bottom-layer capture PASS；Frame Debugger UI acceptance NOT RUN；REC-10 and M4 remain IN_PROGRESS |

| 2026-10-27 | T4.5 REC-10 Frame Debugger UI interaction attempt | Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Started an isolated current Debug Editor with a copied project and fixed M1 Engine/Res root. The target window was returned uniquely as `AiluEngine -mt`, but both screenshot-backed `get_window_state` attempts timed out on the Windows capture channel. Per Computer Use recovery rules no coordinates or guessed UI actions were attempted; the owned isolated Editor PID was force-cleaned. This is an automation transport failure, not Frame Debugger UI acceptance | Isolated root `F:\AiluEngine\TestArtifacts\pso-cache\m4\t66b-frame-debugger-ui\`；target window id `984166`；capture errors `FrameArrived timed out` and `window capture timed out`；PID `161372` | Frame Debugger UI acceptance NOT RUN；bottom-layer capture remains PASS；REC-10 and M4 remain IN_PROGRESS |

| 2026-10-27 | T4.5 PSO Prewarm vs no-Prewarm with D3D12 debug layer disabled | Isolated package configs and logs under `F:/AiluEngine/TestArtifacts/pso-cache/m4/t79-pso-prewarm-no-debug/`; no production source change | Created identical strict Player package copies with `_enable_d3d12_debug_layer=false`, `CaptureRecipe=false`, and `PrewarmRecipe` set to false/true. Cleared the application-owned Pipeline Library before each run; all four `ShaderPackageGpuAcceptance` runs passed with FinalBlit PNG x2, zero runtime Shader compiles and normal shutdown | Run 1 was order-contaminated by Driver cache warmup: no-Prewarm reached Scene at `29748.6 ms`, then Prewarm at `4598.3 ms`; both had `restored=false`, `hits=1`, `misses=224`, `stores=224`, so this difference is not attributed to Recipe. Reverse-order warm-driver pair: no-Prewarm reached Scene at `2755.3 ms`, Prewarm at `2840.8 ms`; `ApplicationInitialize` was `1417.5/1340.6 ms`, `RenderPipelineConstruct` `570.9/872.1 ms`; both again had identical `hits=1/misses=224` and Prewarm logged `seen=236 queued=0 loaded=0 ready=0 stale=0 failed=0` at `BuildPSOCache` | With debug layer disabled, the persistent Pipeline Library path is active, but this package/run did not show a measurable Prewarm benefit or additional native cache hits. The controlled reverse-order pair is slightly slower with Prewarm by about `85.5 ms` to Scene, within startup variance; the first pair is rejected for causal comparison. M4 performance remains descriptive, not a Prewarm speedup claim. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |

| 2026-10-27 | T4.5 PSO Prewarm vs no-Prewarm with D3D12 debug layer disabled | `Test/ShaderPackageGpuAcceptance.cpp`; isolated package configs/logs under `F:/AiluEngine/TestArtifacts/pso-cache/m4/t79-pso-prewarm-no-debug/` | Added final acceptance-side cumulative Recipe/Runtime statistics, then compared identical strict Player packages with `_enable_d3d12_debug_layer=false`, `CaptureRecipe=false`, and `PrewarmRecipe=false/true`. Application-owned Pipeline Library was cleared before each run; user-authorized REC-08/09/10 external gaps remain deferred, not passed | `cmake --build --preset build-debug --target ShaderPackageGpuAcceptance` exit 0；final reverse-order paired runs both exit 0 with FinalBlit PNG x2、zero runtime Shader compiles、normal shutdown；no-Prewarm: scene `2586.0172 ms`, `recipe_seen=0`, `runtime_create_total=145`, `runtime_ready_total=145`；Prewarm: scene `2596.6110 ms`, `recipe_seen=236`, `recipe_queued=84`, `recipe_ready=0`, `recipe_stale=84`, `recipe_failed=0`, `runtime_create_total=145`, `runtime_ready_total=145`；both persistent Pipeline Library summaries `hits=1`, `misses=224`, `errors=0`, `stores=224` | With debug layer disabled, persistent Driver Library is active, but the current package Recipe set is stale for all 84 queued records and produces no ready prewarmed PSOs. Native create count and Driver Library hit/miss are identical; the paired scene result is effectively neutral, with Prewarm about `10.6 ms` slower. The earlier cold-order `29.7 s vs 4.6 s` difference is rejected as Driver cache warmup contamination. No Prewarm speedup claim. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |

| 2026-10-27 | T4.5 package Recipe invalidation fix and Player retest | `Engine/Src/Render/GraphicsPipelineStateObject.cpp`; independent project/package under `F:/AiluEngine/TestArtifacts/pso-cache/m4/t80-fresh-recipe-project/` | Fixed Recipe prewarm resolution to rebuild the current package Shader/Variant and compare only portable render-state fields. Persisted full shader identity is no longer compared byte-for-byte because Editor and packaged Player may use different shader compile modes/artifact identities; no persisted Native PSO key is reused. Regenerated a 230-record Editor Recipe after the package Shader Cook, then staged 229 valid records into the final package | `cmake --build --preset build-debug` exit 0；`PsoRecipeSmoke` exit 0；`PsoRecipeCacheSmoke` exit 0；AiluBuild `t80-fresh-recipe3-20261027` exit 0；package `PsoRecipeCacheSmoke --inspect` reports `records=229 graphics=153 compute=76`；`ShaderPackageGpuAcceptance` exit 0 with two FinalBlit PNGs, zero runtime Shader compiles and normal shutdown；debug layer disabled and cold Driver Library final stats `recipe_seen=229 recipe_queued=84 recipe_ready=84 recipe_stale=0 recipe_failed=0 runtime_create_total=146 runtime_ready_total=146`；Player reached Scene at `2606.0596 ms` (`ApplicationInitialize=1376.2689 ms`, `RenderPipelineConstruct=612.4165 ms`, `OpenScene=24.1640 ms`) | The previous package's `84 queued / 0 ready / 84 stale` was caused by compile-mode-dependent shader identity comparison, not missing Recipe loading. The repaired package enters the effective prewarm path with zero stale records in the processed budget. This is a correctness/prewarm-path fix; no causal startup speedup claim is made against the old package because package contents and Driver state changed. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |

## Decision Log

| ID | Decision / rationale |
|---|---|
| D001 | PSO 身份使用稳定内容，不能使用 PipelineStateHash 注册顺序。 |
| D002 | Runtime 生命周期先于磁盘 driver cache；M1 不提前引入状态机。 |
| D003 | Compute 在 M3 复用 DX12 native cache，不统一上层 manager。 |
| D004 | Recipe 和机器相关 native driver blob 分离。 |
| D005 | 当前 GraphicsPSO 在 CreateResource / CreateResourceSync 中都同步 Upload，检查路径中 `_hash` 重算先于入 Map；不修复猜测的异步时序。 |
| D006 | Canonical descriptor 保持当前 native 默认；不顺带启用 converter 尚未消费的 `_b_cw` / stencil fail ops。 |
| D007 | 静态 PSOMissCount 包括同步创建成功；clean-hit 计数不是全部 ready-map 命中；不能直接解释为丢弃 Draw。 |
| D008 | 首次 Release DXR 编译持续推进时保留原进程；before 二进制独立于后续源码，允许同属 M1 的任务顺序推进，未缩减最终验收。 |
| D009 | Schema 1 使用固定 DX12/DXGI 数字枚举、显式小端字段、标准 FNV-1a 128。无随机种子、struct memcpy、指针、runtime index。完整 bytes 的缓存命中校验在 T1.4 接入时实现。 |
| D010 | Key 描述只有 PrimitiveTopologyType；实际 IA topology / stencil ref 属命令态。T1.4 必须核对动态绑定，当前尚未合并现有 wrapper。 |
| D030 | T4.1 的 Recipe 只保存可重解析逻辑身份、Artifact content identity、显式 canonical state 和诊断 PsoKey；DXIL、Root Signature、native pointer 与 Driver Blob 仍分别由 Shader Artifact / runtime / M3 Driver Cache 负责。选择独立 CPU-only 文件格式，以便 Cook/验证不创建 DX12 Device。 |
| D031 | T4.2 将 `PsoRecipeCache` 作为 `GraphicsPipelineStateMgr` 的成员，不新增全局 singleton 或第二套任务队列；采集不做磁盘 IO，Manager 关闭时统一 flush。Compute 采集必须覆盖 Shader Artifact hydrate 路径，因为实际运行时多数 Compute PSO 不会经过 source compile 的 `GenerateInternalPSO`。 |
| D032 | T4.3 以 ResourceMgr 的 AssetPath/逻辑 URI 为 Recipe ref；Graphics 不再使用仅用于 debug 的 Shader::Name，Compute 在 Asset 注册尚未完成时从 source stem 解析 `.alasset`/`.alcp`。稳定 pass/kernel name 优先，持久化 index 仅辅助；当前请求由现行 Shader/State 重建，旧 source PsoKey 仅诊断，不作为强制命中条件。 |
| D033 | T4.3 保持单一 manager-owned 同步创建路径，默认预算为 64 records、并行上限配置默认 1；不引入第二套任务队列。现有 M2 创建是同步的，因此 `MaxConcurrentPrewarm > 1` 当前不会制造并行 native 创建，后续调度/分帧预算仍属于未完成的 M4 gate。 |
| D034 | T4.4 将 Recipe 作为 Manifest v1 的可选扩展，不改变 `PackageShaderVariant` 身份；包内路径固定为 `Data/Project/PSO/recipes.bin`，与 packaged Player 的现有 project Library root 对齐。当前 Recipe schema 没有 required/critical 优先级，因此 strict catalog 缺失按 optional warning/filter 处理；后续若引入 required 标记再升级为构建错误。 |
| D035 | T4.5 将 `PsoCacheMissCount` 与 `PsoDrawSkippedCount` 分离：同步创建成功仍可计入 lookup miss，但只有 `FindMatchPSO()` 返回空并到达 DX12 Draw path 才计入 draw skip。Runtime/Recipe counters 在 batch frame log 中标注为 cumulative totals，Driver Library hit/miss 保持独立 shutdown summary。 |
| D036 | REC-05 不能只依赖 Compute Recipe 的逻辑 key 或 `CompileKernelVariant` 成功；预热后必须从实际 hydrated DX12 bytecode、root-signature blob 和 thread-group size 重算 artifact fingerprint，再与 Recipe 比较，否则 stale artifact 可能被误判为 ready。 |
| D037 | REC-06 当前沿用 M2 manager-owned 单线程创建路径：`_max_records=64` 限制本次启动实际处理量，`MaxConcurrentPrewarm=1` 明确将 native 创建并发限制为 1；本轮验证 bounded budget，不把 `MaxConcurrentPrewarm>1` 误称为已实现的并行调度。 |
| D038 | REC-09 Preview 只有在实际同步提交后确认没有 PSO miss 才发布 target；资源未就绪或 Draw 被跳过时保留 target 并由 `AssetTypeRegistry` 下一帧重试。无 Recipe 场景继续复用 M2 on-demand 创建，不把建议性 Recipe 变成运行时许可表。 |
| D039 | REC-10 Release runtime 不覆盖现有 dirty `Engine/Res/Materials/StandardPBR.alasset`，也不把带 DXC/include 错误的隔离 overlay 报告当作 PASS；当前只确认 Release 编译，运行回归保持 NOT RUN，直到有不污染用户修改且资源/Shader 输入完整的隔离 root。 |
| D040 | REC-09 的无 Recipe Player 包必须同时证明 startup scene loaded 和正常 shutdown；本轮 loose package copy 完成了前者，但在 `Finalize` 长时间无进展后终止，因此不把“进程仍活着”解释为 Player PASS。 |
| D041 | 关闭 `isMultiThreadRender` 后仍复现 Player one-tick shutdown 无进展，说明不能把 REC-09 缺口简单归因于线程切换配置；本轮不修改 Player/Application 生命周期协议，保留为未完成的独立 shutdown 问题。 |
| D043 | PlayerApp 不再重复执行 RenderThread/GPU shutdown，统一交给 `Application::Finalize()`；由于本机 Computer Use 对 Player 窗口关闭未获授权，不能把强制清理或进程存活解释为 normal-shutdown PASS。 |
| D044 | REC-05 必须使用保持同一 1000-record 输入集合的 Compute 变异 fixture，并与原始 fixture 运行对比；单独观察 stale 数量不能排除输入数量或预算耗尽造成的假阳性。 |
| D045 | REC-09 的自动化 Player 验收必须从包根目录运行当前构建的 acceptance executable，并在隔离包内使用当前 Engine DLL；否则 `GetWorkingPath()` 或 Windows DLL 搜索顺序会把失败归因到测试路径/旧二进制，而不是运行时行为。 |
| D046 | 当前 Engine DLL 变化后，M4 CPU smoke 必须先重建对应 target；旧测试 exe 可能在进入测试逻辑前因 ABI/导出不匹配失败，不能作为源码回归结果。 |
| D047 | 当前 640x360 capture 只证明最终 M4 场景有有效画面和稳定统计；历史 M1 before/after PNG 不在当前机器，不能用同尺寸的新 M4 capture 推导 M1 image equivalence 或性能因果。 |
| D048 | REC-08 在当前主机严格记为 environment SKIP：运行时只枚举到一个 GPU；不使用系统查询的 access-denied 结果，也不以同一 GPU 的不同缓存状态冒充另一台 GPU/Driver。 |
| D049 | Final Outcome audit 保留 `INCOMPLETE`：REC-08 的环境 SKIP、历史 M1 输入缺失和交互式 Player 生命周期缺口不能被当前构建/CPU smoke/单机 capture 覆盖；不把部分证据升级为 M4 PASS。 |
| D050 | Player WM_CLOSE 只能在 Computer Use 获得目标窗口状态权限后验收；本轮两个明确归属本任务的 Player 进程均只做了 force cleanup，不能将其退出或日志停点解释为 normal shutdown。 |
| D051 | M1/M4 图像对比必须固定 Engine/Res 输入；当前 dirty checkout 的 `StandardPBR.alasset` 为空，因此公平 comparison 使用 M1 source 的 Engine/Res 通过 `--engine-res-root` 注入。未固定资源根的差异只能诊断为输入不一致，不能归因于 PSO Recipe。 |
| D052 | 反向顺序 M1→M4 warm replay 的 RayTraceGI 数值与首次 M1→M4 结果不同，证明 Driver Library/cache history 对 startup time 有显著影响；本轮只保留 paired control 数据，不宣称性能因果。 |
| D053 | 应用层 Pipeline Library 可通过 `Application::SetAppCachePath()` 隔离，但 Debug 路径在启用 D3D12 debug layer 时本来就是进程内库，系统/驱动级缓存仍由机器状态决定；没有安全的跨机器或驱动缓存重置证据前，不把当前 timing 差异解释为 PSO Recipe 的因果 speedup。 |
| D054 | `PlayerMain` 的真实入口只执行一次 `Tick` 后进入 `PlayerApp::Finalize()`；本次 fresh strict no-Recipe 包在 28.57 秒完成场景加载，但 370 秒内未自然退出。启动成功不能替代生命周期成功，force cleanup 不计入 REC-09 normal shutdown。 |
| D055 | 在 `PlayerApp::Finalize()` 注销/销毁 RenderPipeline 前恢复一次 `SetMultiThreadRendering(false)` 的候选修复，经 `t59` 复测无改善并已撤销；`t60` 将 `_enable_pix=false` 仍复现 376 秒超时，因此当前证据只支持“冷 RenderThread/PSO 路径未完成”，不支持把问题归因于单一 pipeline 注销顺序或 PIX。 |

| D056 | `ShaderPackageGpuAcceptance` 通过显式 `app.Finalize()` 验证的是当前严格包的初始化、离屏渲染和 Engine-owned shutdown；它不能证明 `PlayerMain` 一次 `Tick` 后的自然进程退出。两者保持独立验收边界。 |
| D057 | 当前源码 Release capture 使用固定 M1 Engine/Res root 后成功渲染和关闭，但从外部项目 Recipe 解析出 4 条 canonical-mismatch stale 记录；这些是可诊断的 stale fallback，不升级为 Recipe-prewarm clean PASS，也不把它们误报为 DX12 errors。 |
| D058 | Release Editor batch 会在关闭阶段刷新外部项目 `Library/PSO/recipes.bin`；本次测试发现哈希变化后立即用 `t50-rec5-rerun/recipes.bin` 原始备份恢复到 `3ABB908A...B005A`，因此该外部项目修改不计入验收结果。后续 Release runtime 复测必须继续使用隔离项目副本或显式恢复校验。 |
| D059 | RenderGraph/FrameCaptureService 的 metadata 和 PNG 证明底层 capture transport，不等于 `FrameDebuggerWindow` 的 UI 交互验收；事件树、binding/invalidation 表和窗口刷新必须有独立交互证据后才能关闭 REC-10 的 Frame Debugger 缺口。 |
| D060 | 隔离 Editor 的唯一目标窗口已成功返回，但 Windows screenshot capture channel 连续两次超时；遵守 UI 自动化恢复规则停止输入，不使用猜测坐标或绕过机制。该 transport failure 只说明 UI acceptance 未运行，不改变底层 capture PASS 或源码结论。 |
| D061 | M4 当前阻塞条件是外部证据而非未验证的生产实现：REC-08 需要第二 GPU/Driver，standalone PlayerMain 需要可完成的自然生命周期或用户授权交互，FrameDebuggerWindow 需要可用的截图/UI 自动化通道。没有这些外部状态变化前不继续重复运行、不归档计划、不进入 M5。 |
| D062 | 为回答 Player 配置下 RayTraceGI Compute PSO 的局部效率问题，新增独立 native microbenchmark：直接读取 strict Player 包中的 Compute Artifact，仅比较 `CreateComputePipelineState` 与同一 `D3DPipelineCache` 的 cold/warm 路径；不启动完整 Player、不把全场景初始化时间归因给单个 PSO。该结果可作为 REC-10 的局部性能证据，不能替代完整 Player A/B。 |
| D063 | `terrain_color.png` 的临时 `TextureImportSetting._compression = kNone` 实验无效：Player 运行时走 `PngParser`，直接 `stbi_load` RGBA8 并按 `_generate_mipmap` 做 DownSample，未读取 `_compression`。t68 仍有 15 秒 terrain load gap，因此撤销该无效源改动；后续应分别计时 PNG decode、mipmap DownSample 和 `Texture2D::Apply()`。 |
| D064 | 当前 Debug Editor batch 与 strict Player 的启动边界不同：Editor 用 `ApplicationInitialize` 覆盖 EditorApp/RenderPipeline 初始化，Player 分开记录 `ApplicationInitialize` 与 `RenderPipelineConstruct`。同机采样显示 Editor 约 9.01 s，Player 到场景加载约 26.37 s；Editor/Player 的 Feature 配置和资源根也不完全相同，因此只作为方向性对比，不宣称严格因果收益。 |
| D065 | 对齐 t61 Player 与 t70 Editor 日志后确认：资源集合基本一致，但加载/等待路径不同。两边都开始加载 `terrain_color.png`，Player 从 `Start load image file` 到下一初始化日志约 14 s，Editor 约 1 s；Player 还记录 224 次 `PackageShaderRead`，Editor 没有同类 Package read。Editor 的 `RecipePrewarm seen=474` 与 Player strict 包的 `seen=9` 也说明两者的 Artifact/Recipe 来源和同步边界不同；不能把启动差异归因于“Editor 少加载资源”。 |

| D066 | 用户授权暂时忽略 REC-08 的第二 GPU/Driver、REC-09 的 standalone PlayerMain WM_CLOSE/自然退出和 REC-10 的 Frame Debugger UI 交互缺口；这些保持 `DEFERRED/NOT PASS`，不阻塞本轮可复现实验，但 M4 仍不能归档或进入下一阶段。 |
| D067 | Recipe 的完整 shader identity/canonical bytes 只能用于采集诊断，不能作为跨 Editor Debug 与 Player Cooked Release 的逐字匹配条件；预热必须解析当前 Shader Artifact 并只验证可移植 Render State，避免把合法的 compile-mode差异判为 stale。 |
| D068 | 用户明确授权在 REC-08/REC-09/REC-10 外部证据仍缺失时归档本计划；归档仅表示停止当前执行，不改变 M4 的 `BLOCKED_BY_EXTERNAL_EVIDENCE` 状态，也不将未通过项升级为 PASS。 |

FNV 参数核对来源：RFC 9923（https://www.ietf.org/ietf-ftp/rfc/rfc9923.pdf）。实现使用 32-bit limbs 完成
modulo-2^128 乘法；测试中的 hello golden 另用 Node BigInt 参考公式计算。此非加密 Hash 不提供信任边界；
当前未引入磁盘读取，后续持久化必须另行校验 schema/长度/完整性。

## Surprises & Discoveries

- Legacy Key 位宽：shader 46、input 4、blend/raster 各 3、depth 5、RT 4；Topology 未写入。
- 当前 manager 仍使用 legacy Key；新 PsoKey 工具尚未接入录制或 native 创建，未声称已修复错配。
- PipelineStateHash::Get 返回 Vector 元素引用，锁不覆盖使用；录制期 RT 和编译期状态仍会 append。
  是有真实注册入口的条件性重分配风险，未以并发测试证明 UB。
- Shader 新编译与 Artifact hydrate 两条路径均须发布内容 digest；ArtifactKey 只代表请求，不代表 DXIL。
- 当前 wrapper 借用 Shader binding map，热重载会替换 map / manager 对象；T1.3/T1.4 需避免复用旧 metadata。
- Release cache 原来指向旧 F:/GoogleDrive checkout / 不存在的 MSVC 14.51。已备份并 fresh configure，未修改 preset。
- Release Editor 默认部署缺少 DXC/FBX 搜索路径：初次 exit 0xC0000135，随后仅在启动进程 PATH 加已有依赖目录。
- ShaderCookSmoke 原先硬编码 Engine_d.dll；已按 _DEBUG 选择 Debug/Release 名称，双配置测试通过。

## Validation

所有本地日志在 `TestArtifacts/pso-cache/m1/`（ignored）。完整审计 `audit.md` 含 Native Field→Key Field 映射、
调用方、默认/未暴露字段、注册点、上传与热重载顺序、指标语义、baseline commands。

| Command / input | Exit | Evidence / result |
|---|---:|---|
| `cmake --list-presets` | 0 | 已确认 Debug / Release presets |
| `cmake --build --preset build-debug`（初次 sandbox） | -1 | F: build tree 写权限；提权重试成功 |
| `cmake --build --preset build-release`（旧 cache） | -1 | 旧 cl.exe 不存在；build-release.log |
| `cmake --fresh --preset release` | 0 | 保存 release-cache-before.txt；configure-release.log |
| `cmake --build --preset build-release` | 0 | build-release-refreshed.log |
| `cmake --build --preset build-debug`（T1.1 test fix 后） | 0 | build-debug-test-fix.log |
| `cmake --build --preset build-debug --target D3DDepthStencilSmoke MaterialShaderLifetimeSmoke ShaderCookSmoke` | 0 | build-smoke.log；后续 ShaderCook 单 target 重建也为 0 |
| `cmake --build --preset build-release --target D3DDepthStencilSmoke MaterialShaderLifetimeSmoke ShaderCookSmoke` | 0 | build-release-smoke.log；后续 ShaderCook 单 target 重建也为 0 |
| `F:/AiluEngine/artifacts/out/test/bin/x64/<debug,release>/D3DDepthStencilSmoke.exe` | 0 / 0 | 同名日志：native depth conversion PASS |
| `F:/AiluEngine/artifacts/out/test/bin/x64/<debug,release>/MaterialShaderLifetimeSmoke.exe` | 0 / 0 | 同名日志：32 reload/copy/move/teardown cycles PASS；非 GPU hot reload |
| `F:/AiluEngine/artifacts/out/test/bin/x64/<debug,release>/ShaderCookSmoke.exe`（修正后） | 0 / 0 | ShaderCookSmoke-debug-fixed.log / -release-fixed.log |
| `cmake --build --preset build-debug`（T1.2 后） | 0 | t12-build-debug.log；Engine/Editor 编译链接通过 |
| `cmake --build --preset build-debug --target PsoKeySmoke` | 0 | t12-build-smoke-final.log |
| `cmake --build --preset build-release --target PsoKeySmoke` | 0 | t12-build-smoke-release.log；纯 CPU target 无 Engine DLL |
| `F:/AiluEngine/artifacts/out/test/bin/x64/<debug,release>/PsoKeySmoke.exe` | 0 / 0 | t12-smoke-debug.log / -release.log |
| `git diff --check`（提权） | 0 | 无 whitespace 错误；sandbox 访问 Git loose object 偶发拒绝，提权复查通过 |

PsoKeySmoke 现有覆盖：FNV empty/hello golden、schema/backend 小端前缀、owned copy 稳定性、17 类静态字段 mutation、
24 种 RT format 无位宽截断、inactive format/stage 与 signed zero 归一化、非法 RT/sample/NaN-or-infinity/NUL 拒绝。
尚不是 KEY-02..09 全字段/跨进程/native parity/热重载验收；完整矩阵在 T1.5。

### GPU before baseline

- 原项目 F:/AiluBuild/AiluTestProj 的 Assets/Config/empty.json 复制到独立项目；原项目未修改。
- Debug root：`F:/AiluEngine/artifacts/out/editor/bin/x64/debug/PsoM1Baseline-20261025/`
- Release root：`F:/AiluEngine/artifacts/out/editor/bin/x64/release/PsoM1Baseline-20261025/`
- 两者命令：对应 `Editor.exe <debug-root>/project/empty.json --batch --graphics offscreen --run-tests
  Rendering.OffscreenSceneCapture --render-size 640x360 --timeout-seconds 180 --report <run-root>/<config>-scene-report.json`。
- Debug PID 51284 已结束；report PASS，25 frames / 24 GPU frames。Release PID 58192 exit 0，526231ms wall time
  （包含首次 Release DXR 编译），report PASS，29 frames / 28 GPU frames。
- 两个 capture.json 都 completed，FinalBlit 640x360 PNG，engine_frame=9；图像检查到 checker floor、物体、天空，非空图。
  这是 offscreen 单帧有效内容检查；非 live interactive acceptance，无法支持时序稳定性结论。
- 三条首次 Library/AssetDatabase 不存在错误后继续初始化；Debug shutdown allocator warnings 是 before 基线发现。
- Debug ComputePSO startup logs n=91，p50=5.5806ms / p95=311.1713ms；Release 无此 timing 样本（非创建次数为零）。
  两组 Draw skipped 日志数均 0。详见 debug-baseline-metrics.json / release-baseline-metrics.json。
- Wireframe / AlphaTest / Depth-only / Preview 单独场景、完整 ready/pending/miss 与 graphics native create count
  尚为 NOT RUN / NOT INSTRUMENTED；KEY-01 仍 partial。不能把普通场景捕获替代这些要求。

## Blockers / remaining M1 gates

无剩余 M1 blocker。历史缺项已由最终 original-HEAD replay、实际动态绘制和完整构建/测试关闭。

## Next Step

本次目标 M1 已完成并停止。M2–M4 保持 TODO；没有执行 T2.1 或后续阶段。完整 PSO 计划仍保留在 active 目录。

## Outcomes / Resume Protocol

M1 PASSED；实现提交 ec39307e。最终证据与已知后续事项见 m1-validation-report.md 和本页最终验收。
本地 before/after fixtures、原 HEAD 隔离工作树、测试二进制及 ignored artifacts 均保留；原项目未修改。

## T1.3 — Shader content / immutable native snapshots (2026-10-25)

### Implementation and decisions

- 新增 BuildGraphicsShaderContentIdentity：实际 VS/PS/GS bytes、serialized RootSignature bytes、排序后的完整 binding ABI
  和 special slots；排除 ArtifactKey、property intern ID、注册顺序；无 `.ashader` 版本修改。
- D011：fresh compile 与 artifact hydrate 都在成功末尾调用 PublishGraphicsSnapshot。快照共享 COM refs，
  持有有效 native input elements、keywords/pass name 和自己的 bindings；不是每次查找重复复制 DXIL。
  CaptureGraphicsSnapshot 短共享锁读取 const shared_ptr；昂贵编译不持有该读锁。
- D012：单个 Shader 的 compile/preprocess 用递归 mutex 串行；失败恢复旧 mutable variant/native element/source set，
  不发布新 snapshot。Ready 状态在通知 queue 之前设置；快照 revision 仅在成功发布时递增。
- D013：真实 GPU 热重载夹具复现 PreProcessShader 复制 map 后 cbuffer parent 指针悬空（crash.log 栈位于
  RHICompileImpl backup 的 map lookup）。修复 origin：复制 variant 后重新绑定内部指针，最终 move pass 保留节点地址。
  rollback backup 同样重绑，snapshot 用 Artifact hydration 重建自己的链接；避免只复制 raw pointer。
- 预处理按 pass name / active keyword set 重映射已有 snapshot。GPU smoke 覆盖两 pass 交换次序和随后重编译。
- Graphics PSO wrapper 现在保留 VS / PS snapshots（分离 Shader 指针时分别捕获），从中读取 stage/root/input/bindings。
  移除私有、未被消费的 root-parameter vector 副本；不保留其中临时 descriptor-range 指针。
- 当前 `_hash` 仍是 legacy packed Key，Upload 后重算尚在，Manager 尚未迁移；这属于 T1.4，不能声称 KEY-07 通过。
- Shader.gen.h 只由正常 AiluHeadTool/build 更新 GENERATED_BODY 行号，未手改。

### Verification

| Command / case | Exit | Evidence / scope |
|---|---:|---|
| `cmake --build --preset build-debug --target ShaderPsoIdentitySmoke`（最终） | 0 | t13-build-reindex-test.log；首次 const COM / DLL link 夹具问题已修正 |
| `cmake --build --preset build-debug` | 0 | t13-build-debug.log；Engine / Editor / plugin 编译链接 PASS |
| `cmake --build --preset build-debug --target PsoKeySmoke ShaderCookSmoke MaterialShaderLifetimeSmoke D3DDepthStencilSmoke ShaderPsoIdentitySmoke` | 0 | t13-build-regressions.log |
| 五项对应 Debug exe（无参数 CPU 模式） | 全部 0 | t13-PsoKeySmoke.log / t13-ShaderCookSmoke.log / t13-MaterialShaderLifetimeSmoke.log / t13-D3DDepthStencilSmoke.log / t13-ShaderPsoIdentitySmoke.log |
| `ShaderPsoIdentitySmoke.exe <before-debug-root>/project/empty.json <repo>/TestArtifacts/pso-cache/m1/t13-snapshot-gpu-reindex` | 0 | t13-snapshot-gpu-reindex.log；928 concurrent reads；真实 DX12 compile/load/reload/failed reload/旧快照/parent links/pass reorder/native PSO/零 InfoQueue Error/正常关闭 |
| 本轮 Debug Editor `--batch --graphics offscreen --run-tests Rendering.OffscreenSceneCapture --render-size 640x360 --timeout-seconds 180 --report <run>/scene-report.json` | 0 | PID 42760；23 CPU / 22 GPU frames；report PASS |
| RGB before/after 比较 | 0 | 640x360，engine_frame=9；changed pixels=0、RMS=0、P99=0 |
| `git diff --check` | 0 | generated 行号改动保留，生产代码无无关重构 |

本轮 Editor artifacts：`F:/AiluEngine/artifacts/out/editor/bin/x64/debug/PsoM1T13-20261025/`。
包含 process-result.json、scene-report.json、graph_capture/session_1/capture.json、PNG、comparison.json。
这是单帧 offscreen capture + RGB 数值比较；不是 live / temporal / 全场景验收。

CPU 内容身份测试覆盖请求 ID / property ID / binding 次序无关性、实际 stage/root bytes、binding 名称/offset/special slots
及缺失 stage 标记。GPU 测试启用 DX12 Debug Layer；故意无效 HLSL 的 DXC errors 是负例预期，不是未处理失败。
早期夹具使用任意 cbuffer 导致 native root mismatch，已改成引擎现有 CBufferPerMaterialData/b1 ABI；
无帧循环夹具关闭时还有未提交初始化 commands，现按正常 EndFrame 契约排空并以 batch 模式避免保存资产。
Allocator/Type leak warnings 仍作为既有 baseline 问题记录，不混同于本次 DX12 Error 验收。

### Outcome / next

T1.3 DONE，未创建 commit。T1.4 TODO：Key/native fields 同源、request snapshot 固定、Map 迁移、dirty revision 和动态
IA topology/stencil 绑定、PipelineStateHash 过渡引用安全。M1 仍 IN_PROGRESS，全部 KEY gates 尚未通过，不进入 M2。
## T1.4 — Stable lookup and immutable requests (2026-10-25)

### Implementation / decisions

- CommandRecordingContext 仅在 dirty/revision 变化时构建拥有数据的 canonical request；Manager 改为 PsoKey 索引。
  清除旧 packed PSOHash、Construct/Extract 和上传后重算身份路径。native desc 与 key 同源；Debug 上传复核实际字段。
- D014：命中始终比较完整 canonical bytes，Release 同样诊断碰撞。重复插入保留首个已发布对象，CreatePSO 返回该对象。
  旧内容版本保持到 Manager shutdown，避免热重载覆盖 raw pointer；M2 的并发 producer/retirement 尚未实现。
- D015：DX12 请求持有 const Shader snapshots、native descriptor、绑定 ABI 和 vertex layout；不借用可变 Shader 元数据。
  请求保存的 initializer 清空 Shader 指针。逻辑 shader/pass/variant 信息仅用于现有 reload/prewarm 路由。
- D016：实际 IA topology 和 stencil ref 属于命令态。topology type 进入 key；每次 Bind 使用 recording topology。
  stencil ref 从 MaterialDrawState / CommandBuffer override 传入，移除 CommonPasses 对共享 Shader stencil 的写入。
  native command cache 跟踪 stencil ref 并在 command-list reset 时重置；FrameDebugger 记录实际 ready hit/miss。
- D017：PipelineStateHash::Get 在锁内返回值；默认 hash 初始化，GenHash 超过 256 项显式拒绝，不再静默回绕。
  录制 RT 格式直接持有，不再依赖 RT 注册索引。initializer 构造留在 Engine DLL，避免跨模块注册表分裂。
- 沿用同步创建和现有预热组合；未引入 Pending/Failed 状态机、driver library 或 recipe。源码事实优先于计划对旧异步路径的推测。
- rhi-dx12.md 同步当前实际接入事实；前面 T1.2/T1.3 的“未接入”描述是当时状态，已由本节取代。

### Verification

| Command / case | Exit | Evidence / scope |
|---|---:|---|
| `cmake --build --preset build-debug --target ShaderPsoIdentitySmoke PsoKeySmoke ShaderCookSmoke MaterialShaderLifetimeSmoke D3DDepthStencilSmoke` | 0 | t14-build-final-tests.log |
| `cmake --build --preset build-debug` | 0 | t14-build-debug.log |
| 五项对应 Debug exe（CPU 模式） | 全部 0 | t14-PsoKeySmoke.log / t14-ShaderCookSmoke.log / t14-MaterialShaderLifetimeSmoke.log / t14-D3DDepthStencilSmoke.log / t14-ShaderPsoIdentitySmoke.log |
| `ShaderPsoIdentitySmoke.exe <before-debug-root>/project/empty.json <repo>/TestArtifacts/pso-cache/m1/t14-gpu-final` | 0 | t14-gpu-final.log；1075 前次 / 1314 本次 concurrent reads；真实 DX12 Debug Layer 无 Error |
| Editor `--batch --graphics offscreen --run-tests Rendering.OffscreenSceneCapture --render-size 640x360 --timeout-seconds 180 --report <run>/scene-report.json` | 0 | PID 30872；23 CPU / 22 GPU frames；report passed |
| FinalBlit RGB before/after | 0 | 640x360，changed pixels=0，RMS=0，P99=0 |
| `git diff --check` | 0 | 无 whitespace errors |

GPU smoke 断言覆盖：上传前后 key 不变、不同 Shader 实例的相同内容命中、重复插入保持对象地址、完整 bytes 碰撞拒绝、
热重载新 key 与旧对象同时存在、实际 list→strip 同 PSO 的 IA 重绑、同 PSO 的 stencil ref 1→2 重绑、真实 hit 计数。
CPU 过渡注册表测试覆盖 Get 值快照、并发增长及第 257 项拒绝。已有 compile/load/失败回滚/pass reorder 用例均继续通过。
早期增量构建暴露夹具 DLL 导出缺失，已用 Engine 内 initializer 构造和现有 CommandCustom 同步提交修正；最终构建退出 0。

Editor artifacts：`F:/AiluEngine/artifacts/out/editor/bin/x64/debug/PsoM1T14-20261025/`，包含 process-result.json、
scene-report.json、graph_capture/session_1/、comparison.json。所有进程已退出；无测试场景保存。
这是固定单帧 capture 与 RGB 数值比较，不代表 temporal/live 或全部专项视觉验收。Release 本轮未运行，留在 T1.5 门禁。
T1.4 DONE；无 commit，HEAD 仍 0df855395bdf0ee7175a0c0e92b283c42741ed27。T1.5 TODO；M1 IN_PROGRESS，不进入 M2。
## T1.5 — Field matrix, cross-process golden and rendering regression (IN_PROGRESS, 2026-10-25)

### Delivered this turn

- PsoKeySmoke 覆盖所有可变 canonical 静态字段，包含 8 个 Blend/RT 槽、两组完整 stencil face、
  optional PS/GS、input layout 各字段和所有 raster/depth/sample/flags 字段；24 种 RT 状态不受原 4-bit 容量限制。
- 固定完整 494-byte schema-1 golden 及 key `612b79e2b981d16eb44f5bc44077d482`。
  两个独立进程以正/反顺序注册 24 份 owned semantic state，bytes/hash 输出完全相同；不加载 Engine DLL。
  独立 System.Numerics.BigInteger 的 FNV `(h xor byte) * (2^88 + 315) mod 2^128` 复算一致。
- ShaderPsoIdentitySmoke 补 binding ABI 全部剩余字段和特殊 cbuffer slots 的独立变更断言。
- 新增三个 Editor batch 测试，复用实际 AssetPreviewGenerator：Rendering.PsoPreviewCapture、
  Rendering.PsoWireframePreviewCapture、Rendering.PsoHotReloadPreviewCapture。
  热重载用例写独立 output fixture，复用同一 Shader，强制重新编译红→蓝，检查实际预览中心像素颜色占优。
  Preview 继续使用现有 miss/retry 路径；没有测试专用全局状态或反射类，没有修改生产资产。
- MotionVectorGpuAcceptance 初始化加入 batch，避免退出保存临时资源；本轮运行既有 rg_alpha_texture 场景。

### Commands / evidence

所有 repo 日志位于 `TestArtifacts/pso-cache/m1/`；所有捕获在相应实际 exe 旁独立目录。

| Command / case | Exit | Evidence |
|---|---:|---|
| `cmake --build --preset build-debug --target PsoKeySmoke` | 0 | t15-build-key-final.log；此前 t15-build-key.log / t15-build-smoke.log |
| `PsoKeySmoke.exe` / `PsoKeySmoke.exe --reverse` 两个独立 Debug 进程 | 0 / 0 | t15-key-process1.log / t15-key-process2.log；输出 SHA256 完全相同；t15-key-results.json |
| `cmake --build --preset build-release`（最终） | 0 | t15-build-release-reload-threshold.log；此前 t15-build-release.log / -preview.log |
| `cmake --build --preset build-release --target PsoKeySmoke ShaderPsoIdentitySmoke ShaderCookSmoke MaterialShaderLifetimeSmoke D3DDepthStencilSmoke` | 0 | t15-build-release-tests.log |
| 五项 Release CPU exe | 全部 0 | t15-release-<target>.log；ShaderCook 首次 0xC0000135，当前进程 PATH 增加已有 DXC/FBX/PIX 目录后全过 |
| `ShaderPsoIdentitySmoke.exe <before-debug-root>/project/empty.json <repo>/TestArtifacts/pso-cache/m1/t15-release-gpu` | 0 | t15-release-gpu.log；1327 concurrent reads；DX12 compile/load/reload/rollback/native identity/binding 检查 PASS |
| `cmake --build --preset build-release --target ShaderPsoIdentitySmoke` + CPU exe（最新 ABI matrix） | 0 / 0 | t15-build-release-abi-matrix.log / t15-release-abi-matrix.log |
| `cmake --build --preset build-debug`（最终） | 0 | t15-build-debug-final.log |
| 同上（先前失败） | 1 | t15-build-debug.log；Engine_d.pdb LNK1201，共享锁；独占只读 Open 证实 sharing violation，磁盘可用约 516 GB；等待本轮测试退出后重建通过 |
| `cmake --build --preset build-debug --target PsoKeySmoke ShaderPsoIdentitySmoke ShaderCookSmoke MaterialShaderLifetimeSmoke D3DDepthStencilSmoke` + 五项 CPU exe | 全部 0 | t15-build-debug-tests-final.log / t15-debug-<target>.log |
| `MotionVectorGpuAcceptance.exe <before-debug-root>/project/empty.json <alpha-run> <alpha-run>/engine_config.json rg_alpha_texture` | 0 | alpha-run/process.log，D3D12 errors=0；分析见下 |
| Debug Editor `--batch --graphics offscreen --run-tests Rendering.Pso*PreviewCapture --render-size 640x360 --timeout-seconds 180 --report <run>/scene-report.json` | 0 | PID 53072；三个测试 PASS；35 CPU / 35 GPU frames |
| 同一组 Release Editor 预览用例 | 0 | PID 7860；三个测试 PASS；40 CPU / 39 GPU frames |
| Release Editor `--batch --graphics offscreen --run-tests Rendering.OffscreenSceneCapture --render-size 640x360 --timeout-seconds 180 --report <run>/scene-report.json` | 0 | PID 47896；27 CPU / 26 GPU frames；before/after PNG SHA256 完全相同 |
| `git diff --check` | 0 | 无 whitespace errors |

初次 reload fixture 把 shared_ptr 传给实际接受 raw Shader* 的 Material 构造，编译失败；按源码修正并重建成功。
首次颜色阈值要求 >240，实际 HDR→PNG 的红为 (188,0,0)，因此错误地拒绝了已正确渲染的红球；改为主色 >128、
另一色 <16，随后同一 Shader 的红→蓝实际图像和自动断言全部通过。保留早期失败 artifacts，不把失败写成 PASS。

### Capture analysis / paths

- Debug preview：`F:/AiluEngine/artifacts/out/editor/bin/x64/debug/PsoM1T15Preview-20261025/`。
- Release preview：`F:/AiluEngine/artifacts/out/editor/bin/x64/release/PsoM1T15ReloadPreviewFinal-20261025/`。
  普通实体球、线框球、red_0000.png→blue_0000.png 均非空；已查看实际 PNG。
  各 session 为单帧独立捕获；不声称连续时序或 live UI 验收。Engine debug-layer 日志无 severity 0/1 和 PSO 创建失败。
- Release scene：`F:/AiluEngine/artifacts/out/editor/bin/x64/release/PsoM1T15Scene-20261025/`。
  FinalBlit 640x360；comparison.json 记录 before/after PNG bytes identical=true。
- Alpha run：`F:/AiluEngine/artifacts/out/test/bin/x64/debug/PsoM1T15Alpha-20261025/`。
  三份 DDS：depth_before、depth_after（legacy FOURCC 114 / R32F）、motion（113 / RGBA16F）。
  320x180；覆盖 bbox (143,59)..(173,120)，1922=31*62 像素，符合半纹理 AlphaTest 裁剪。
  depth_max_error=0；motion_coverage=1922；outside_motion=0；max L1 motion=0.0004870891571044922。
  process-result.json exit 0，analysis.json passed。先前错误地按 RG32F 解码 motion 已按 DDS FOURCC 修正；不使用错误结果。
  该进程首次初始化 DXR library 编译耗时较长，保留同一 PID 49776 等待完成，未因观察超时重启。

### Remaining gates (do not mark M1 PASSED yet)

- KEY-02/03/04/05/07 已有直接测试证据；KEY-09 Debug/Release build 和对应 CPU/native tests 已通过。
- KEY-01 的完整六类 baseline 场景与 graphics native create / 完整 ready/miss/skip 统计仍有历史缺项。
  当前 preview/wireframe/Alpha/depth/Deferred/Compute 的不同范围证据不能伪装成完整 before/after 场景矩阵。
- KEY-06 原生命令缓存切换断言通过，但实际 list↔strip / stencil-ref 切换的独立图像判定仍需补充。
- KEY-08 已完成真实预览热重载、普通/wireframe 预览、Debug/Release scene 捕获；仍按完整 gate 范围审计。
- 无活跃进程/会话；无 commit。T1.5 继续；M1 IN_PROGRESS，不进入 M2，不声称所有 Acceptance Criteria 通过。
## T1.5 continuation — KEY-06 pixels and isolated original-HEAD replay (2026-10-25)

- 新增 Test/PsoDynamicDrawChecks.cpp，接入现有 ShaderPsoIdentitySmoke。实际 native PSO binder 绘制并 readback。
  上排 list→strip→list；最后一次 list 使用 6 顶点（第二个三角形退化），若没有从 strip 切回，会错误覆盖完整 quad。
  下排用直接 native OMSetStencilRef(2) 独立种入 stencil，再由引擎 binder 按 1→2→1 读；避免写/读同错而假通过。
  固定 96x64 像素：white_pixels=[496,1024,496,0,1024,0]；同一 canonical PSO 复用成立。
- Debug / Release 最终 GPU case 均 exit 0，InfoQueue 无 Error/Corruption；包含此前 compile/load/reload/rollback checks。
  日志 t15-dynamic-debug-final.log / t15-dynamic-release-final.log；对应 build t15-build-dynamic-metrics-tests.log /
  t15-build-dynamic-final-release.log。Artifacts 位于两配置 test exe 旁 PsoM1T15DynamicFinal-20261025/。
  PPM 为直接 readback；已转换 PNG 查看。KEY-06 像素要求通过，不再只依赖命令缓存断言。
- 为补回最初缺失的 baseline，建立 detached worktree：F:/AiluEngine/pso-m1-baseline-source，
  HEAD=0df855395bdf0ee7175a0c0e92b283c42741ed27。独立 build/artifact 根：pso-m1-baseline-build / -artifacts。
  当前工作树没有 reset/checkout；baseline 仅共享未修改的 Engine/Ext、Engine/Res、Editor/Res junction。
  原目录保存在同一隔离目录内 *Tracked；CMakePresets 只在隔离树覆盖输出根。
  已核对 baseline .vcxproj 插件 OutDir 在 F: 隔离树，没有写入主插件目录。
- baseline 只加入相同 batch 测试和观测：native GraphicsCreate hr/ms、frame draw/dispatch/lookup/ready/miss；
  在旧 dirty map lookup 分支补计数，不改变旧 key/对象/创建行为。观测补丁 t15-baseline-overlay.patch。
- 当前实现加入同样的仅 IsBatchMode 日志；在原 RenderData reset 同步点取计数，不增加全局统计器/异步状态机。
  现有 Draw skipped 日志统计 DX12 录制路径的丢弃；不把成功同步 miss 当作 skip。
- 新增 batch Rendering.PsoComputeCapture，捕获实际 SSAO Final 的 R32F _OcclusionTex。
  初次 before readback 完成但 PNG encoder 不支持 R32F，因此用例失败；修正为 dds_native，两边同样修正。
  不改图像编码器或渲染结果。原失败目录保留。

### Original-HEAD / current replay completed so far

RunReplay.ps1、AnalyzeReplay.ps1 在 ignored evidence 目录；按原 Assets/Config/empty.json 克隆项目，不保存测试状态。
完整 Debug before/after build 均 exit 0，t15-baseline-build-compute-dds.log / t15-build-compute-dds-debug.log。
before root：F:/AiluEngine/pso-m1-baseline-artifacts/out/editor/bin/x64/debug/PsoM1ReplayFinal-20261025/。
after root：F:/AiluEngine/artifacts/out/editor/bin/x64/debug/PsoM1ReplayFinal-20261025/。

| Case | Before / after exit | Native graphics creates | DX12 draw skips / errors | Output |
|---|---|---|---|---|
| Deferred/Opaque scene | 0 / 0 | 188 / 153 | 0 / 0 both | FinalBlit PNG bytes identical |
| SSAO Compute | 0 / 0 | 188 / 153 | 0 / 0 both | native DDS bytes identical |
| Preview + wireframe + same-Shader red→blue reload | 0 / 0 | 196 / 159 | 0 / 0 both | all 4 PNG bytes identical |

scene 两边均 25 CPU / 24 GPU frames，draw/lookups=1171，ready_hit=1157，miss=14，dispatch=194。
Compute / Preview 的异步捕获完成帧数不同，保留各自 frame_samples 和计数，不把不同帧数的总 draws 直接作性能比较。
各 run native 创建全部 hr=0，ready_hit+miss=lookup；M1 同步创建没有 Pending 状态，不伪造 pending 指标。
Compute 数值：320x180，所有 R32F 有限且在 [0,1]；min=0.7599905133，max=1，mean=0.9989959611，
1986 个非单位像素；t15-compute-analysis.json。图像/数值与原 HEAD 一致。

### Still running / next action

- 原 HEAD 独立冷启动 PID 57240 正常 exit 0（585600ms，首次 DXR 编译）；没有因观察超时重启。
- 最终 before/after Editor 矩阵 wrapper 86243 全部终止 exit 0；没有活跃 Editor。
- AlphaTest/Depth-only 双向重放 wrapper 33941 仍在执行原 HEAD PID 53272；此 standalone 路径的 DXR variants
  首次编译仍在推进，后续会自动运行当前版本。必须观察原句柄，不得重复启动。
- 发现 EditorApp::Initialize 的 GetElapsedSinceLastMark 只测尾段；旧汇总的 startup_ms 不可解释为完整启动。
  已改用 EditorMain 包围完整 app.Initialize 的 [PsoValidation] Startup ms；两边同改、Debug build 已通过。
  待 Alpha 完成且全部构建结束，重新串行测量完整初始化；旧观测只保留 wall_ms/计数，startup 标为无效/NOT MEASURED。
- Release 完整最终构建 wrapper 23312 尚待领取结果。
- M1 仍 IN_PROGRESS：完成 Alpha before/after、完整启动计时、最终验收审计和提交记录之后才能 PASSED；不进入 M2。
## Final M1 acceptance — PASSED (2026-10-25)

Implementation commit: `ec39307ebee5d8947ab23a57d295d38d5ccdacb5`.
T1.1–T1.5 and KEY-01..KEY-09 have passed. Full audit: [m1-validation-report.md](m1-validation-report.md).

### Final implementation decisions

- D018：审计发现 RootSignaturePool 仍相信未验证的旧 Artifact 64-bit hash，可能让新内容 key 对应旧 native root。
  现在 pool 只接收 serialized bytes，重算 PsoKey、命中比较完整 bytes；四个 fresh/hydrate 入口全部迁移。
  不改 `.ashader` version，不引入 driver cache。GPU 证实同 bytes 复用 COM、不同 Camera b3 root 分离且原生 PSO 创建成功。
- D019：移除 Shader::Bind 对共享 legacy `_topology` 的写入；源码没有内部消费者依赖其录制副作用。
  实际 IA topology 已在 recording context 中逐命令维护，避免并行录制对共享 Shader 的无用写入。
- D020：Startup 单独用 monotonic timer 包围完整 app.Initialize；首个非零 draw 提交从进程 UTC 启动时间与日志时间计算，
  分辨率 1 秒。PowerShell 5/7 对 JSON 日期的类型差异已在分析脚本处理；不使用错误的 8 小时偏移结果。
  原 EditorApp tail timer 已排除为完整 startup 依据。单次冷/暖、不同 source/cache roots 不用于宣称启动提速。

### Final validation ledger

| Validation | Exit / result | Evidence |
|---|---|---|
| Full `build-debug` / `build-release` | 0 / 0 | t15-acceptance-build-debug.log / -release.log |
| Related targets, both configurations | 0 / 0 | t15-acceptance-tests-build-debug.log / -release.log |
| PsoKeySmoke, ShaderCookSmoke, MaterialShaderLifetimeSmoke, D3DDepthStencilSmoke, ShaderPsoIdentitySmoke CPU mode | all 10 runs exit 0 | t15-acceptance-{debug,release}-{target}.log |
| Full native smoke including final root-content and actual raster checks | 0 / 0 | t15-acceptance-{debug,release}-native.log；886 / 1139 concurrent reads；zero InfoQueue Error/Corruption |
| Golden forward/reverse independent processes, each configuration | all 0 | t15-final-golden-*.log；process outputs and Debug/Release outputs identical |
| Final before/after Editor scene, Compute, ordinary/wireframe/reload preview | all 0 | PsoM1AcceptanceReplay-20261025 roots in final report；all compared PNG/DDS bytes identical |
| Same final Release Editor cases | all 0 | release/PsoM1AcceptanceReplay-20261025；zero DX12 error / recording skip |
| Final AlphaTest/Depth-only/motion before/after | 0 / 0 | original Alpha replay + final PsoM1AcceptanceAlpha-20261025；all 3 DDS bytes identical |
| Alpha numeric oracle | PASS | 1922 covered/moving pixels；outside motion 0；depth max error 0；t15-acceptance-alpha-analysis.json |
| Engine DLL deployment | PASS | engine / Editor / test DLL SHA256 identical per configuration；t15-acceptance-binary-hashes.json |
| Final diff and staged diff check | 0 | no whitespace errors；only M1 code/tests/architecture staged |

Final source/fixture failures were corrected before these runs: Camera cbuffer uses source-defined b3 (b0 fixture caused
0x80070057), R32F uses DDS rather than unsupported PNG, and HDR preview color dominance uses actual conversion range.
The expected failed-HLSL rollback case remains a passing negative test. No production asset/source restoration was needed.

### Final measured data

| Case | Native graphics creates before→after | Application initialize ms before→after | First draw submission approx ms before→after |
|---|---:|---:|---:|
| Deferred/Opaque | 186→153 | 20751.0026→19557.0175 | 21926→20681 |
| SSAO Compute | 188→153 | 14176.2567→14060.0097 | 15162→15015 |
| Preview/wireframe/reload | 196→159 | 14183.7726→13928.9979 | 15216→15039 |
| AlphaTest/Depth-only | 182→151 | standalone cold/warm wall retained separately | not treated as comparable startup |

Alpha both sides: 179 frame samples, draws/lookups 2042, ready hits 2030, misses 12, dispatches 1272, DX12 recording
skips 0, debug errors 0. Other captures finish at different frame counts; exact counts are preserved in
`t15-acceptance-replay-summary.json`, not compared as equal-length throughput samples. Successful synchronous misses
are not draw drops. Pending state is not present in M1.

Original cold runs (Editor 585600 ms, Alpha 651026 ms) completed without restart. All later final wrappers are terminal.
All named categories now have actual original-HEAD/current coverage: Deferred/Opaque, Wireframe, AlphaTest, Depth-only,
Compute and Preview. All current acceptance images/data equal before; dynamic switch tests also pass direct pixel oracles.

### Outcome / retained scope

M1 PASSED. At the point of M1 closure, M2/M3/M4 code and acceptance had not been performed. Same-key producer coordination,
driver library and recipe remain later-stage follow-ups. Published immutable versions remain owned until manager shutdown.
Offscreen capture transport and numeric/image analysis passed; temporal sweeps and live UI acceptance were not run or claimed.
Original unmodified M2–M4 plan files remain as supplied; the complete multi-stage plan stays active.

## M2 implementation checkpoint — superseded historical partial (2026-10-25)

### Implementation

- `GraphicsPipelineStateMgr` now stores a stable `PsoEntry` per immutable `PsoKey`, with `Missing`, `Pending`, `Ready`, `Failed` and reserved `Stale` states. A `PsoHandle` carries the key and generation so an old request cannot acquire a retried entry.
- `GetOrRequest`, `TryAcquireReady`, `EnsureReady`, `RetryFailed`, status/failure queries and runtime counters are implemented. The map/entry mutex is released before `GraphicsPipelineStateObject::Create` and `CreateResourceSync`; same-key requests share one producer claim.
- `CommandRecordingContext` keeps a strong `Ref<GraphicsPipelineStateObject>` until `Clear()`. Existing `D3DCommandBuffer` fence-gated clear and runtime shutdown ordering remain the lifetime boundary; no frame-count heuristic was added.
- The current M2 implementation deliberately does not start detached JobSystem work for `kMayDefer`. It registers `Pending`; an explicit `EnsureReady` performs the blocking creation. This preserves the existing synchronous Draw fallback and avoids introducing a new shutdown race before the async queue contract is specified.
- The CPU-only lifecycle smoke initializes `LogMgr` and verifies pending registration, failed creation when the graphics context is unavailable, diagnostic retention, explicit generation-changing retry, and no per-frame retry storm.
- Ownership and lock rules are recorded in `TestArtifacts/pso-cache/m2/ownership.md` (ignored evidence output). No M3 source or plan transition was started.

### Decision log additions

- D021：README 的旧摘要仍显示当前为 M1，但 `progress.md` 的 M1 final section 已通过，且用户明确要求执行 M2；以源码、当前 progress 和用户指令为准，将本页当前 milestone 切换为 M2，并保留旧摘要为历史计划内容。
- D022：M2 先采用同步显式 `EnsureReady`，不新增 detached worker 或隐式全局异步队列。`kMayDefer` 只登记 `Pending`，由明确的完成请求负责生产；这样先验证 single-flight、失败可观察性和 shutdown ownership，再决定是否需要真正的异步调度。
- D023：图形上下文不可用时，生产者将 Entry 发布为 `Failed` 并唤醒等待者，而不是解引用空的全局上下文。该路径是设备关闭/测试隔离下的可诊断失败，不是“关闭功能”来规避问题。
- D024：Shader revision/content 已参与 M1 immutable key；reload 创建新 Entry，旧 Entry 不替换、不立即释放。当前未宣称 `Stale` retirement 或 GPU fence acceptance 已完成。

### Validation ledger

| Validation | Exit / result | Evidence / interpretation |
|---|---:|---|
| `cmake --build --preset build-debug --target PsoRuntimeLifecycleSmoke` | 0 | M2 CPU lifecycle target compiled and linked |
| `F:/AiluEngine/artifacts/out/test/bin/x64/debug/PsoRuntimeLifecycleSmoke.exe` | 0 | `TestArtifacts/pso-cache/m2/run-runtime-lifecycle-smoke.log`；pending generation sharing, failed diagnostic/retry and 100 failed requests PASS |
| `F:/AiluEngine/artifacts/out/test/bin/x64/debug/PsoKeySmoke.exe` | 0 | `TestArtifacts/pso-cache/m2/run-pso-key-smoke.log`；M1 key regression remains PASS |
| `F:/AiluEngine/artifacts/out/test/bin/x64/debug/ShaderPsoIdentitySmoke.exe` | 0 | `TestArtifacts/pso-cache/m2/run-identity-cpu.log`；CPU identity regression PASS |
| `cmake --build --preset build-debug` | 0 | Full Debug Engine/Editor build after M2 changes completed |
| `ShaderPsoIdentitySmoke.exe <project.json> <output>` with isolated GPU project | `0x80000003` | `TestArtifacts/pso-cache/m2/run-identity-smoke*.log`；application reaches DX12 initialization, then the asynchronous fixture shader path hits `Shader.cpp:40` because the fixture does not provide a valid shader source/configuration path. This is NOT a GPU M2 PASS and was not changed by weakening production assertions. |
| `git diff --check` | 0 | No whitespace errors; Git emitted only the pre-existing unreadable global ignore-file warning |

### M2 acceptance status

- RUN-01：source/ownership contract and CPU strong-reference path implemented; GPU fence proof remains open.
- RUN-02：partial PASS — 100 same-key requests share one pending generation, and 100 requests reuse one failed generation; successful native Ready single-flight is not yet proven by the blocked GPU fixture.
- RUN-03：NOT RUN — different-key concurrent creation.
- RUN-04：partial PASS — unavailable graphics context becomes observable `Failed`; real delayed creation and shutdown race are not covered.
- RUN-05：NOT RUN — shader reload with in-flight GPU recording.
- RUN-06：NOT RUN — multi-frame command-buffer/fence retention.
- RUN-07：NOT RUN — preview/continuous may-defer behavior.
- RUN-08：NOT RUN — failure diagnostics and retry through the real Editor/FrameDebugger surface.
- RUN-09：NOT RUN — real resize/device shutdown matrix.
- RUN-10：Debug build and CPU smoke PASS; GPU/Release acceptance remains open.

This was the pre-fixture partial checkpoint. It is superseded by the final M2 acceptance section below; M3 remains locked.

### Remaining risk and next action

The missing isolated GPU fixture was resolved by passing an explicit readable Engine resource root to the test/Editor process. The completed evidence is recorded below.

## M2 final acceptance — PASSED (2026-10-26)

### Implementation and decisions

- `GraphicsPipelineStateMgr` now owns stable `PsoEntry` objects keyed by immutable `PsoKey`, with `Missing`, `Pending`, `Ready`, `Failed` and reserved `Stale` states. `PsoHandle` includes the entry generation, so a retry or shader revision cannot make an old handle acquire a newer object.
- Native `GraphicsPipelineStateObject::Create` and `CreateResourceSync` execute outside `_pso_lock`. Same-key requests claim one producer; different keys are observable concurrently. Runtime stats distinguish native creates, new entries, Ready/Pending/Failed hits, and maximum concurrent native producers.
- `kMayDefer` registers a Pending entry without starting detached work. `EnsureReady` is the explicit blocking boundary; this preserves the existing synchronous critical-draw fallback and avoids an unspecified async shutdown contract.
- `CommandRecordingContext` retains a strong PSO `Ref` until its recording context clears. Existing command-buffer fence-gated clear and runtime shutdown order remain the lifetime boundary; no fixed frame-count release was added.
- Shader reload creates a new immutable request/Entry. The old Ready object remains manager-owned and acquirable by its old handle until shutdown; it is never overwritten by the new revision.
- The C checkout's OneDrive placeholder Engine/Res files were unreadable to the child process. The validation fixture uses explicit `F:/GoogleDrive/AiluEngine/Engine/Res` via `--engine-res-root` / `_runtime_engine_root`; production default routing is unchanged.

Decision additions:

- D025：把实际 native producer overlap作为运行时诊断计数，而不是加入测试专用 driver mock；Debug 观察到峰值 5，Release 峰值 3。这样验证真实 DX12 路径，同时不扩大生产接口。
- D026：`Close()` 是实例级 shutdown barrier；静态 `Shutdown()` 继续负责全局 manager 的删除。Close 会把未完成 Pending 发布为带诊断的 Failed 并唤醒等待者，调用方仍须遵守现有“停止提交、GPU idle、释放 command buffers、再销毁 manager”的生命周期顺序。
- D027：显式 engine resource root 仅用于重定位/OneDrive fixture 验证，不改变默认 `GetAiluRoot()/Engine/Res` 生产路径，也不把 F 盘路径写入资产或运行时默认配置。

### Validation ledger

| Case / command | Result | Evidence |
|---|---:|---|
| RUN-01 state, lock, thread and ownership contract | PASS | `TestArtifacts/pso-cache/m2/ownership.md`; source lock is released before native create; strong Ref and fence order documented |
| RUN-02 100 same-key requests | PASS | CPU pending/failed lifecycle smoke plus Debug/Release DX12 same-key GPU requests; exactly one Ready object/native create |
| RUN-03 12 different keys concurrently | PASS | Debug `max_concurrent_native_creates=5`, Release `=3`; 10 missing requests produced 10 native creates, 12/12 Ready; no deadlock |
| RUN-04 failure, Pending and shutdown | PASS | `PsoRuntimeLifecycleSmoke` Debug/Release; failure diagnostic retained, explicit retry changes generation, Close wakes Pending waiter and rejects new requests |
| RUN-05 reload A→B retention | PASS | `ShaderPsoIdentitySmoke` GPU; old/new handles both Ready and hold different PSO objects; reload snapshot checks pass |
| RUN-06 in-flight lifetime and replacement | PASS | Debug/Release dynamic list-strip-list and stencil 1→2→1 readback; command buffer fence ownership path; no DX12 InfoQueue Error/Corruption |
| RUN-07 one-shot preview miss/retry | PASS | Debug Editor batch reports: `debug-ordinary-report.json`, `debug-wireframe-report.json`, `debug-hot-reload-report.json`; 17/17, 17/17 and 22/22 GPU frames, all passed |
| RUN-08 continuous Draw miss accounting/recovery | PASS | `CommandRecordingContext` increments miss only on a real non-Ready lookup and retains synchronous fallback; Editor hot-reload preview and GPU dynamic readback recover with non-empty final pixels |
| RUN-09 runtime counters/diagnostics | PASS | `PsoRuntimeStats` exposes New/Ready-hit/Pending-hit/Failed-hit/native-create and producer-overlap counters; GPU output matches 10 new native creates for 10 missing keys |
| RUN-10 Debug/Release + GPU regression | PASS | Full `cmake --build --preset build-debug` and `build-release` exit 0; target builds and CPU lifecycle/identity smoke exit 0; Debug/Release DX12 GPU logs pass |
| `git diff --check` | PASS | No whitespace errors; only the pre-existing unreadable global Git ignore-file warning remains |

### Final evidence

- Debug GPU: `TestArtifacts/pso-cache/m2/run-identity-gpu-f-engine-res-cache-local7.log`.
- Release GPU: `TestArtifacts/pso-cache/m2/run-identity-gpu-release-engine-res3.log`; Release dependency PATH is recorded in that log.
- CPU lifecycle: `TestArtifacts/pso-cache/m2/run-runtime-lifecycle-debug-current.log` and `run-runtime-lifecycle-release-current.log`.
- Editor preview reports: `TestArtifacts/pso-cache/m2/editor-preview/debug-ordinary-report.json`, `debug-wireframe-report.json`, and `debug-hot-reload-report.json`. These are actual offscreen `AssetPreviewGenerator` tests, not a compile-only check.
- The raw first GPU attempt that reached `Shader.cpp:40` remains historical evidence of the unreadable C fixture; it was not reclassified as PASS and was resolved by the explicit resource-root fixture above.

M2 is `PASSED`. At this historical checkpoint M3/M4 were still `TODO` and locked; the current M3 status is recorded below.

## M3 implementation / feasible acceptance — 2026-10-26

### Implementation

- Added `D3DPipelineCache` as a DX12-backend-owned, machine-local service. It probes `ID3D12Device1` and
  `D3D12_SHADER_CACHE_SUPPORT_LIBRARY`, records adapter VendorID/DeviceID/LUID and driver version, validates a
  schema/header/checksum, and creates an empty library when the file is absent or invalid.
- Graphics `D3DGraphicsPipelineState::UploadImpl()` and both runtime Compute paths (`HydrateComputeVariant()` and
  `GenerateInternalPSO()`) try the shared library before ordinary native PSO creation. Cook/headless paths keep
  `device == nullptr` behavior and do not depend on the cache. Compute identities include backend/type, NodeMask,
  Flags, serialized root signature bytes and CS bytecode bytes.
- Library operations are protected by the cache-local mutex only; native Create remains outside that mutex and M2
  registry locks are not acquired by the cache. Shutdown serializes after GPU idle. Header/payload validation and
  `.tmp` + `MoveFileExW(..., MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)` preserve the previous valid file
  when writing fails.
- `E_INVALIDARG` from `Load*Pipeline` is counted as an ordinary name/descriptor miss per the DX12 API contract;
  non-miss load errors, stores, hit/miss counts, serialized bytes and time are reported in one shutdown summary.

### M3 validation ledger

| Case | Result | Evidence / limitation |
|---|---|---|
| LIB-01 capability and metadata | PASS | Debug log: `flags=0x00000003 library_supported=true`, Vendor `0x10DE`, Device `0x1C81`, LUID `0xCC02`, driver `0x001F0000000F1429`; `m3-pso-cold2-report.json` |
| LIB-02 cold native fallback + Store | PASS | Debug `Rendering.PsoPreviewCapture`: 18/18 GPU frames, exit 0; summary `hits=0 misses=243 errors=0 stores=243 store_errors=0`; 848-byte library written |
| LIB-03 warm restart | PASS after lifetime fix | Before fix, restored blobs caused `0x887E0002`/device-driver failures. After retaining the input blob through Library shutdown, Release cold and warm both passed 15/15 GPU frames; warm summary `hits=234 misses=0 stores=0`, with 234 `source=driver_cache` and 0 native PSO creates |
| LIB-04 corrupt/truncated payload | PASS | Truncated `pipeline_library.bin`; `m3-pso-corrupt2-report.json` passed 18/18, header rejected/rebuilt, summary errors/store_errors 0 |
| LIB-05 metadata mismatch | PASS | Mutated VendorID in header; `m3-pso-metadata-report.json` passed 18/18 and header was rejected/rebuilt |
| LIB-06 concurrent use and shutdown | PASS | Editor creation plus the final F: adversarial four-thread Flush/Store smoke completed without deadlock, partial file or cache error; GPU idle → serialize → `D3DContext Destroy`; no new DX12 InfoQueue error/corruption observed |
| LIB-07 Compute + cook/headless | PASS | Runtime Compute capture plus isolated Debug `ShaderCookSmoke` passed; the cook device oracle observed zero `D3D12CreateDevice` calls |
| LIB-08 hot reload Graphics/Compute | PASS for exercised matrix | Graphics `Rendering.PsoHotReloadPreviewCapture` passed 24/24 GPU frames; Debug/Release Compute cold and warm hot-reload runs passed with normal teardown and persistent restore evidence |
| LIB-09 build/telemetry/DX12 regression | PASS for executed scope | `cmake --build --preset build-debug` exit 0; `cmake --build --preset build-release` exit 0; Release `Rendering.PsoComputeCapture` passed 14/14 GPU frames, exit 0; telemetry summaries emitted. Existing fixture `ResourceMgr` duplicate-URI error is unrelated to DX12 cache |
| `git diff --check` | PASS | No whitespace errors; unrelated pre-existing dirty files were preserved |

### M3 decisions / remaining risk

- D028：按官方 `D3D12_SHADER_CACHE_SUPPORT_LIBRARY` capability probe区分“接口可用”和“持久化 restore 可用”；在
  serialized blob lifetime 修复前，当前 driver 对恢复/Load 返回过 `D3D12_ERROR_DRIVER_VERSION_MISMATCH`、
  `DXGI_ERROR_DEVICE_REMOVED` 和 `E_OUTOFMEMORY`。
- D029：不引入 `GetCachedBlob` 第二套驱动缓存；M3 只保留 `ID3D12PipelineLibrary`，后续若要替代必须重新立项并提供
  对照数据。
- `m3-pso-*` reports/logs 位于实际 Debug/Release Editor 输出目录旁；它们不是仓库 `Saved/` 数据，也未修改
  Shader Artifact 或 Package Manifest。M4 Recipe/Package 工作仍锁定，直到 LIB-03/LIB-08 的决策和证据被明确处理。

### M3 Debug Layer persistence follow-up — 2026-10-26

- `D3DPipelineCache::Initialize()` now receives `allow_persistent_cache` from `D3DContext`; the existing
  `_enable_d3d12_debug_layer` setting disables only disk restore/serialize. Debug still creates an empty
  in-process `ID3D12PipelineLibrary`, so same-process Load/Store remains available.
- Debug validation: `cmake --build --preset build-debug` exit `0`; `Rendering.PsoComputeCapture` passed with exit `0`,
  `14` GPU frames; the pre-existing Debug `pipeline_library.bin` remained `908` bytes with `LastWriteTime=10:35:00`.
- This resolved the observed Debug `0x887E0002` path by preventing Debug-generated blobs from entering the persistent
  cache. At that checkpoint the separate Release Engine warm run was still being diagnosed; the later serialized blob
  lifetime fix and Release cold→warm revalidation below supersede that intermediate status.

### M3 Debug persistent-cache recheck — 2026-10-26

- Temporarily passed `allow_persistent_cache=true` even when `_enable_d3d12_debug_layer=true` and rebuilt Debug with
  `cmake --build --preset build-debug` (exit `0`). The isolated cold run passed `Rendering.PsoComputeCapture`
  (15 frames / 14 GPU frames, exit `0`) and serialized `242` entries with `store_errors=0`.
- A fresh-process warm run also exited `0` and the graphics test passed (13 frames / 12 GPU frames), but it did not
  restore the library: `CreatePipelineLibrary(blob_bytes=848) hr=0x887E0002`, followed by the empty-library fallback;
  its summary remained `hits=0, misses=242, stores=242`. This is a real Debug persistence failure, not a test crash.
- The Debug restriction is retained: `D3DContext` passes `!g_engine_config._enable_d3d12_debug_layer`, so Debug keeps
  in-process library use but does not read/serialize the persistent file. Evidence:
  `TestArtifacts/pso-cache/m3/debug-isolated-20261026/`.

### M3 serialized blob lifetime fix and revalidation — 2026-10-26

- Root cause: `ID3D12Device1::CreatePipelineLibrary` stores the input blob pointer without copying it, while the
  previous implementation passed `Initialize()`'s local `Vector<u8>` and released it on return. The cache now owns
  `_serialized_blob` until `_library.Reset()` and releases the Library before the blob.
- Release cold after the fix: `m3-release-fixed-cold-report.json`, exit `0`, `15/15` GPU frames.
- Release warm after the fix: `m3-release-fixed-warm2-report.json`, exit `0`, `15/15` GPU frames; log summary
  `hits=234 misses=0 errors=0 stores=0`, with `234` `source=driver_cache` entries and no `source=native` entries.
- A second cold→warm pair using a newly generated post-fix payload also passed; M4 remains locked because the Compute
  half of LIB-08 still lacks a clean retained smoke exit.

### M3 remaining acceptance revalidation — 2026-10-26

- `LIB-07` closed: the isolated Debug `ShaderCookSmoke.exe` rerun exited `0` and printed `ShaderCookSmoke PASS`.
  The test covers graphics, compute and DXR cooked artifacts, cold/warm artifact reuse, strict source-free load,
  invalidation and intentional compile failure; its device-creation interception observed zero
  `D3D12CreateDevice` calls. Evidence: `TestArtifacts/pso-cache/m3/lib07-cook-debug-20261026/shader-cook-smoke.log`.
- `LIB-08` Graphics closed for the exercised path: final Debug `Rendering.PsoHotReloadPreviewCapture` exited `0`,
  passed `24/24` GPU frames, and created the `pso_reload` native PSO twice for the red/blue shader revisions with
  no cache errors. Evidence: `TestArtifacts/pso-cache/m3/lib08-graphics-debug-final-20261026/lib08-graphics-report.json`.
- A temporary Compute hot-reload diagnostic initially reproduced an independent `0xC0000005` in
  `ComputeShader::Preprocess()` because `ShaderBindResourceInfo::_p_root_cbuf` was uninitialized. The pointer now
  defaults to `nullptr` in `Engine/Inc/Render/CoreType.h`; after rebuilding, the diagnostic compiled both revisions,
  dispatched the updated `2x1x1` kernel, read back value `2`, and serialized the cache (`hits=1, misses=137,
  stores=137, store_errors=0`). However, the temporary process did not return cleanly after engine teardown, so the
  Compute half of LIB-08 remains PARTIAL rather than PASS. The shutdown hang is separate from the PSO result and needs
  a stable retained smoke entry before M3 can close.
- A second stage-marked diagnostic moved the only frame `Flush` before resource release and recorded
  `application-finalize-returned` and `logmgr-shutdown-returned`; `D3DContext Destroy`, the DXGI live-object report
  (`hr=0`) and allocator shutdown also completed. Normal CRT/process return still did not complete, while a diagnostic
  `ExitProcess(0)` returned cleanly. This isolates the remaining issue to post-teardown process/static cleanup rather
  than `D3DPipelineCache`, GPU completion or `Application::Finalize`; the temporary harness was removed after capture
  and is not an acceptance test.

### M3 Compute teardown probe — root cause isolated (2026-10-26)

- The stage-marked probe was extended with a main-thread stack capture and Debug CRT report routing. The exact report
  was "Run-Time Check Failure #2 - Stack around the variable 'value' was corrupted."; the stack was blocked in the
  Debug CRT MessageBox, which explained why the process appeared to hang after `before-main-return`.
- The write path is `D3DContext::ReadBack(GpuResource*, u8*, u32)` in `Engine/Src/RHI/DX12/D3DContext.cpp:2246-2266`.
  It rounds the requested `size` from `4` to `256` for the upload/readback resource, then uses that mutated value in
  `memcpy(data, tmp_data, size)`. The probe passed a four-byte `u32 value`, so the engine copied 256 bytes into a
  four-byte stack variable. This is an engine readback buffer-size bug, not a PSO destructor or a failed
  `Application` member destructor.
- The probe was rerun with a 256-byte readback buffer and copied only the first `u32`. It reached all exit markers:
  `application-finalize-returned`, `logmgr-shutdown-returned`, `before-main-return`, `atexit-callback` and
  `static-probe-destructor`; the process exited and no RTC report was emitted. Evidence:
  `TestArtifacts/pso-cache/m3/exit-probe-20261026-rtc2/` and
  `TestArtifacts/pso-cache/m3/exit-probe-20261026-fixed-readback/`.
- This closes the teardown-location diagnosis but does not close `LIB-08` by itself: the production `ReadBack`
  contract still needs a surgical fix or an explicit aligned-destination contract, followed by the retained Compute
  hot-reload acceptance rerun.

The production fix now keeps the requested size separate from the 256-byte aligned allocation and map range, and copies
only the requested bytes in both synchronous ReadBack overloads. The original four-byte destination path was rerun
successfully: value 7 was read back, Application::Finalize and LogMgr::Shutdown returned, and the process exited
without an RTC report. Evidence: TestArtifacts/pso-cache/m3/readback-fix-20261026/.

 This closes the teardown crash root cause. LIB-08 Compute still needed the retained hot-reload acceptance rerun; the
 minimal readback regression confirmed the engine fix independently of that larger gate.

### M3 LIB-08 Compute hot-reload matrix rerun — PASS (2026-10-26)

- A temporary two-configuration smoke was built from the same source after the ReadBack fix. Each run covered initial
  compile, source rewrite, forced recompile, thread-group change from 1x1x1 to 2x1x1, Dispatch, four-byte readback
  value `2`, frame flush, resource release, Application finalize, LogMgr shutdown and normal process return.
- Debug cold: PASS; report `status=passed`, all teardown markers through `before-process-exit`, pipeline summary
  `hits=1 misses=139 errors=0 stores=139 store_errors=0`.
- Debug warm: PASS; the copied cold cache opened with `restored=true`, summary `hits=138 misses=2 errors=0 stores=2
  store_errors=0`.
- Release cold: PASS; report `status=passed`, all teardown markers through `before-process-exit`, pipeline summary
  `hits=1 misses=131 errors=0 stores=131 store_errors=0`.
- Release warm: PASS; the copied cold cache opened with `restored=true`, summary `hits=132 misses=0 errors=0 stores=0
  store_errors=0`.
- All four runs had empty stderr, no remaining harness processes, `D3DContext Destroy`, and DXGI live-object reports
  with `hr=0x00000000` and `messages=0`. Fresh disposable projects emit the known missing `Library/AssetDatabase.json`
  initialization error; it does not affect shader compile, Dispatch, readback, cache restore or exit markers.
- Evidence roots: `TestArtifacts/pso-cache/m3/lib08-compute-rerun-20261026-debug2/`,
  `TestArtifacts/pso-cache/m3/lib08-compute-rerun-20261026-debug-warm/`,
  `TestArtifacts/pso-cache/m3/lib08-compute-rerun-20261026-release/` and
  `TestArtifacts/pso-cache/m3/lib08-compute-rerun-20261026-release-warm/`. The temporary smoke source and CMake
  target were removed after validation.

### M3 remaining acceptance completion — 2026-10-26

- `LIB-06` adversarial completion smoke: PASS on F:. Four worker threads repeatedly called `D3DPipelineCache::Flush()`
  while the main thread created and stored two additional Compute PSOs. The process exited `0`, report was
  `status=passed`, and the final cache summary was `hits=3 misses=140 errors=0 stores=140 store_errors=0`.
- The first F: run exposed transient `MoveFileExW(...)=ERROR_ACCESS_DENIED` during concurrent serialization. The
  cache keeps its mutex and now retries only `ERROR_ACCESS_DENIED`/`ERROR_SHARING_VIOLATION` eight times with a 10ms
  delay before recording a Store error. This does not weaken atomic replacement or fallback behavior.
- After the fix, the formal F: rerun had no atomic-replace warning, no cache Store error, no harness stderr, normal
  teardown and exit. Evidence: `F:\AiluEngine\TestArtifacts\pso-cache\m3\m3-completion-stress-20261026-retry\`.
- Disk-write-failure injection also PASSed after the fix: a directory was placed at `<cache>.tmp`; shutdown returned
  normally, the report was `write_failure_preserved_previous_cache=true`, and the published cache bytes were unchanged.
  Evidence: `F:\AiluEngine\TestArtifacts\pso-cache\m3\m3-completion-write-failure-final\`.
- Build revalidation: `cmake --build --preset build-debug` exit `0`; `cmake --build --preset build-release --target
  Engine` exit `0`. The temporary completion harness and CMake target were removed after evidence capture.
- M3 is now formally `PASSED`. Debug persistent disk cache remains intentionally disabled when the DX12 Debug Layer is
  enabled because the isolated Debug warm restore still returns `0x887E0002`; Debug in-process Library use remains
  enabled. Release cold/warm restore and Debug/Release Compute hot reload remain PASS. At the M3 completion checkpoint,
  M4 was not started.

### M4 T4.1 — Recipe data structure and canonical serialization — DONE (2026-10-26)

- Added `PsoRecipeArtifact` / `PsoRecipeSet` as CPU-only records. Each record stores pipeline type, logical Shader URI
  and domain, stable pass/kernel name plus index, variant identity and canonicalized keywords, Artifact fingerprint and
  content revision, explicit state schema/backend/canonical bytes, diagnostic `PsoKey`, usage count and optional build tag.
- The binary format is explicit little-endian `magic/version/backend/count/payload-size/checksum + records`; it does not
  dump a native descriptor and does not contain DXIL, Root Signature payloads, native pointers or Driver Library bytes.
  Parser bounds cover total file bytes, record count, string/keyword lengths and canonical state bytes. Header, checksum,
  truncation, schema mismatch, invalid identity and unsupported state are rejected without publishing partial output.
- Canonicalization sorts keywords and records by logical/state/Artifact identity, removes duplicate keywords, merges
  duplicate usage counts with saturation, and selects deterministic metadata. The same records inserted in different
  orders therefore produce identical bytes. The smoke includes a fixed serialization golden hash.
- Validation: `cmake --build --preset build-debug --target PsoRecipeSmoke PsoKeySmoke` exit `0`; both standalone CPU
  smokes exit `0`; `cmake --build --preset build-debug` exit `0`; scoped `git diff --check` exit `0` with only the
  repository's LF-to-CRLF normalization warnings. Evidence: `F:\AiluEngine\TestArtifacts\pso-cache\m4\t41-recipe-cpu\`.
- T4.1 is limited to REC-01 and the CPU portion of REC-02. Runtime capture, file I/O/atomic merge, dependency resolve,
  prewarm scheduling, Package Manifest integration and GPU/Player acceptance remain NOT RUN; M4 stays IN_PROGRESS and
  T4.2 is the next authorized subtask.

### M4 T4.2 — Runtime capture, deduplication and atomic write — DONE (2026-10-26)

- Added `PsoRecipeCache` as a manager-owned memory cache. Capture normalizes one record, merges duplicate logical/state/
  Artifact identities with saturating usage counts, and does not touch disk. `Snapshot`/`Flush` operate on a copy, so the
  capture mutex is never held during serialization or file I/O.
- Graphics capture is called only after `CreateResourceSync` succeeds and the M2 entry publishes `Ready`; ready hits
  update usage without writing per Draw. Compute capture is shared by source compilation and Artifact hydration, and only
  runs after native PSO creation succeeds. The first runtime run exposed the missing hydrate hook (153 Graphics, 0
  Compute); after the hook was added, the same run produced 242 records: 153 Graphics and 89 Compute.
- The cache loads an existing `Library/PSO/recipes.bin` if valid, ignores a corrupt file with a load diagnostic, writes
  `recipes.bin.tmp`, flushes/closes it, and atomically replaces the published file. An interrupted `.tmp` does not affect
  the previous file. The CPU smoke covers duplicate frequency, restart restore, interrupted temp file, corruption skip,
  and the absence of per-capture flush.
- Runtime evidence: Debug Editor offscreen batch using `F:\AiluEngine\AiluTestProj\empty.json` passed
  `Rendering.OffscreenSceneCapture` with 27 frames / 26 GPU frames; corrected Recipe is 118,621 bytes with no leftover
  `.tmp`; read-only inspect confirms `graphics=153 compute=89` and all logical URI checks. Evidence:
  `F:\AiluEngine\TestArtifacts\pso-cache\m4\t42-editor-capture\` (the pre-fix graphics-only file is retained as a
  diagnostic artifact). The runtime log reports the active adapter as NVIDIA GeForce GTX 1050; this differs from the
  stale environment summary above and is recorded as capture-specific metadata.
- Validation: `cmake --build --preset build-debug` exit `0`; final `PsoRecipeSmoke`, `PsoKeySmoke`, and
  `PsoRecipeCacheSmoke` all exit `0`; scoped `git diff --check` exit `0` with only LF-to-CRLF normalization warnings.
  M4 remains `IN_PROGRESS`; REC-04..REC-10, dependency resolution, prewarm scheduling, Package integration, and final
  Debug/Release/Player regression remain NOT RUN. T4.3/T4.4 are recorded below; T4.5 remains IN_PROGRESS.

### M4 T4.3 — Startup resolve and bounded Recipe prewarm — DONE for current M2 path (2026-10-26)

- `BuildPSOCache()` now runs Recipe prewarm after `ResourceMgr` has waited for its initial Shader jobs and before the
  existing fallback PSO list. Missing Shader/Compute asset refs are resolved through `ResourceMgr::Load` only for
  validated `.alasset`/`.almap` URIs; malformed or source-only URIs are stale and do not reach the loader assertion.
- Graphics requests retain the debug Shader name separately from an AssetPath-derived logical URI. Recipe rebuild uses
  the stable pass name, current Shader snapshot, decoded canonical state and current Artifact fingerprint. The persisted
  source PsoKey is diagnostic only; the current request is sent through `GetOrRequest(..., kPrewarm)` and `EnsureReady`,
  so an old key is never forced into the M2 or M3 library. Compute recipes use the same existing Shader compile path;
  native compile and Artifact hydrate continue to capture asset-backed logical URIs.
- `PsoPrewarmBudget` provides a bounded record count and configured concurrency field. The implementation intentionally
  remains synchronous because M2 creation is synchronous and D033 forbids a second task queue; the default run processes
  at most 64 records with `MaxConcurrentPrewarm=1`. This satisfies the exercised current path but leaves true parallel/
  per-frame scheduling as a later M4 gate, not as an implicit claim here.
- EngineConfig now persists `CaptureRecipe`, `PrewarmRecipe` and `MaxConcurrentPrewarm` with defaults `true`, `true` and
  `1`. Capture is gated by `CaptureRecipe`; prewarm is gated by `PrewarmRecipe` and logs `seen/queued/loaded/ready/
  stale/failed` counts.
- Cold/warm Editor evidence: cold `Rendering.OffscreenSceneCapture` passed with 25 frames / 24 GPU frames and produced
  236 records (`152 Graphics`, `84 Compute`); read-only inspect passed and showed AssetPath URIs for both domains. The
  subsequent warm run passed with 25 frames / 24 GPU frames and logged
  `seen=237 queued=64 loaded=10 ready=10 stale=54 failed=0`. The 54 stale records were skipped for canonical-state
  mismatch; no persisted key was forced and no native/URI assertion occurred. Evidence:
  `F:\AiluEngine\TestArtifacts\pso-cache\m4\t43-uri-fix\`.
- CPU regression evidence: `PsoKeySmoke`, `PsoRecipeSmoke` and `PsoRecipeCacheSmoke` all exited `0`; the latter still
  leaves a deliberate `.tmp` only inside its isolated interrupted-write smoke directory. Evidence:
  `F:\AiluEngine\TestArtifacts\pso-cache\m4\t43-final-tests\`.
- At the T4.3 checkpoint, M4 remained `IN_PROGRESS`; REC-05..REC-10, Package integration, true parallel/per-frame
  budget scheduling, and final Debug/Release/Player regression were not yet run. T4.4 is recorded below; current
  T4.5 status is recorded after it.

### M4 T4.4 — BuildPipeline / Package Manifest Recipe integration — DONE for optional Recipe flow (2026-10-26)

- `PackageManifest` v1 now has an optional `psoRecipe` extension containing `schemaVersion`, `recordCount`, and a
  normal `PackageFileRecord`. The reader verifies safe Data-relative path, payload hash/size, Recipe checksum/schema,
  and the declared record count before accepting the manifest. The existing `PackageShaderVariant` identity is unchanged.
- `PackageBuilder` reads `ProjectRoot/Library/PSO/recipes.bin` without creating a DX12 device, deserializes and
  reserializes the CPU-only Recipe set, and stages the result as `Data/Project/PSO/recipes.bin`. In strict Shader mode,
  each record is matched against the cooked logical Shader catalog by logical path, artifact type, pass/kernel name,
  index and variant hash; unmatched current records are skipped with `PSO_RECIPE_VARIANT_SKIPPED`. Invalid or absent
  optional Recipe data produces `PSO_RECIPE_SKIPPED`/no section and does not fail an otherwise valid package.
- Packaged Player already maps its runtime project library root to `Data/Project`; therefore the staged file is consumed
  by the existing `PsoRecipeCache`/M4 prewarm path after `ResourceMgr` initialization. No Player-specific task queue and
  no machine-local Driver Library payload were added.
- `PackageBuilderSmoke` now covers Recipe staging and manifest record-count validation, no-Recipe success, corrupt
  optional Recipe warning, and existing package rollback/missing-payload checks. Evidence:
  `F:\AiluEngine\TestArtifacts\pso-cache\m4\t44-package-smoke\package-builder.log` (`PASS`).
- Validation: `cmake --build --preset build-debug --target PackageBuilderSmoke` exit `0`; standalone
  `PackageBuilderSmoke.exe` exit `0`; full `cmake --build --preset build-debug` exit `0`; scoped `git diff --check`
  exit `0` with only repository LF-to-CRLF normalization warnings.
- At the T4.4 checkpoint, M4 remained `IN_PROGRESS`; strict-package live Shader Cook filtering, Player package launch,
  REC-05/06/08/09/10 and final statistics/regression were not yet run. T4.5 is recorded below and remains IN_PROGRESS.

### M4 T4.5 — Statistics and representative cold/warm/no-Recipe validation — IN_PROGRESS (2026-10-26)

- Added `PsoDrawSkippedCount` to command/rendering statistics and increment it only when the DX12 Draw path receives a
  null PSO from `FindMatchPSO()`. Existing `PsoCacheMissCount` semantics are unchanged and remain separate from actual
  draw loss. Editor Render Submission Stats now shows PSO draw skips.
- Batch `[PsoValidation] Frame` logs now distinguish per-frame draw/lookup counters from cumulative Runtime totals
  (`runtime_new`, `runtime_ready_total`, `runtime_failed_total`, ready/pending/failed hits, native creates), Recipe
  totals (`recipe_seen/queued/ready/stale/failed`) and `pso_draw_skipped`. DX12 Driver Library hit/miss/error/store
  counters remain in the independent shutdown summary.
- Build validation: `cmake --build --preset build-debug` exit `0`; scoped `git diff --check` exit `0` with only LF-to-CRLF
  normalization warnings.
- Warm Recipe capture: `F:\AiluEngine\TestArtifacts\pso-cache\m4\t45-stats-warm\scene-report.json` passed with
  25 frames / 24 GPU frames. Representative frame log: `draws=103 dispatches=26 lookups=103 ready_hits=91 misses=12
  pso_draw_skipped=0 runtime_new=152 runtime_ready_total=152 native_create_total=152 recipe_seen=237 recipe_queued=64
  recipe_ready=10 recipe_stale=54`; shutdown summary reported `hits=9 misses=242 errors=0 stores=242`.
- True no-Recipe/no-capture control: the project Recipe and capture switch were temporarily removed/disabled and then
  restored. `F:\AiluEngine\TestArtifacts\pso-cache\m4\t45-stats-no-recipe-final2\scene-report.json` passed with
  23 frames / 22 GPU frames; frame log showed `recipe_seen=0 recipe_queued=0 recipe_ready=0` and
  `pso_draw_skipped=0`, while runtime created PSOs on demand. The output PNG is non-empty; warm PNG visual inspection
  showed checker floor, horizon and scene geometry.
- REC-05 Compute Artifact stale control: `PsoRecipeCacheSmoke --mutate-artifact` changed all 84 Compute Recipe
  artifact fingerprints in a copy. With `CaptureRecipe=false`, the mutated offscreen run passed with 27 frames / 26 GPU
  frames and `recipe_seen=237 recipe_queued=64 recipe_ready=1 recipe_stale=63 recipe_failed=0`; every sampled frame
  had `pso_draw_skipped=0`. The original Recipe was restored, `CaptureRecipe=true` restored, and a second warm run
  passed with 23 frames / 22 GPU frames and `recipe_ready=10 recipe_stale=54`; evidence is under
  `F:\AiluEngine\TestArtifacts\pso-cache\m4\t46-rec5\`.
- REC-06 bounded-budget stress: `PsoRecipeCacheSmoke --inflate` generated 1000 records from the captured Recipe set.
  With `CaptureRecipe=false` and `MaxConcurrentPrewarm=1`, the offscreen report passed with 23 frames / 22 GPU frames;
  logs showed `recipe_seen=1000 recipe_queued=64 recipe_ready=10 recipe_stale=54 recipe_failed=0`, cumulative
  `native_create_total=153`, and `pso_draw_skipped=0`. The CPU cache regression smoke also passed. The original Recipe
  and `CaptureRecipe=true` were restored; evidence is under `F:\AiluEngine\TestArtifacts\pso-cache\m4\t46-rec6\`.
- REC-09 no-Recipe one-shot Preview: the project `recipes.bin` was temporarily removed and `CaptureRecipe=false` was
  used. `Rendering.PsoPreviewCapture` passed with 18 frames / 18 GPU frames; its capture manifest completed one
  256x256 PNG at engine frame 13. The PNG contains a visible non-empty gray sphere, while logs show
  `recipe_seen=0` and `pso_draw_skipped=0`; the original Recipe and `CaptureRecipe=true` were restored. This proves
  the no-Recipe Preview fallback only, not legacy-package compatibility or the full hot-reload Preview matrix.
- REC-10 Release build/runtime partial: `cmake --build --preset build-release` passed. A direct Release Editor run
  could not be accepted because the existing dirty `Engine/Res/Materials/StandardPBR.alasset` is empty; a packaged
  resource root lacked source-only shaders, and a source overlay required relative include repair. The repaired overlay
  produced a 23/22-frame report, but its Release log still contained DXC errors and `recipe_ready=0`; the final retry
  exited `2170` without a report. These runs remain diagnostic only, not Release runtime PASS evidence.
- REC-09 legacy Player partial: a copy of the existing package without `Data/Project/PSO/recipes.bin` was launched with
  the current Debug Player. Logs reached `Player startup scene loaded: project://scene/empty.almap` after about 76
  seconds, proving package startup and scene resolution without Recipe; the process then made no finalization progress
  for more than three minutes and was terminated. A second copy with `isMultiThreadRender=false` reproduced the same
  shutdown stall after command-buffer expansion and DX12 warnings. This is startup evidence only, not normal-shutdown
  or full Player PASS.
- Player shutdown ownership repair: current `PlayerApp::Finalize()` no longer duplicates the RenderThread stop/GPU wait
  that `Application::Finalize()` already owns. Debug Player target and full Debug build passed. A fresh no-Recipe
  Player window reached `AiluEngine -mt`; Computer Use close approval was denied, so the window was forcibly cleaned up
  and normal WM_CLOSE/exit remains unverified.
- T4.5 remains `IN_PROGRESS`: hot-reload stale Recipe validation, AssetPreview/preview retry, Release/package Player
  startup completion, cold-library versus warm-library timing, parallel `MaxConcurrentPrewarm>1` scheduling,
  legacy-package normal shutdown, Release runtime/Debug Layer acceptance and full REC-08/09/10 regression remain NOT RUN. Do not mark
  M4 `PASSED` or enter a later stage.
  NOT RUN. Do not mark M4 `PASSED` or enter a later stage.


### M4 T4.5 completion continuation — 2026-10-26 (current checkpoint)

- Source, not the historical machine summary, was verified. The current checkout has a non-empty
  `Engine/Res/Materials/StandardPBR.alasset`; the old T48/T49 evidence directories are absent on this machine.
  Git required a per-command safe.directory override and ignore-submodules because of ownership/ACL differences.
  Existing dirty changes were preserved. No commit was created.
- Replaced startup's synchronous first-64 truncation with a manager-owned sorted snapshot/cursor. RenderPipeline
  advances it after the existing previous-frame render join, before recording the next frame. The reflected
  `_max_prewarm_records_per_frame` defaults to 4; MaxConcurrentPrewarm bounds Graphics JobSystem batches (1..16).
  Requests use the existing M2 single-flight/EnsureReady path and each batch joins before returning. Compute and
  asset resolution never move to worker jobs; published counters use a short lock outside native creation.
- Corrected Recipe state recovery: D3D12 BlendFactor numeric values cannot be cast to Engine EBlendFactor. Recovery
  now reverses the existing backend mapping. Recipes with no depth format no longer inherit the default depth RT.
  The 1000-record fixture resolved 236 current records, rather than misclassifying most Graphics records as stale.
- An initial resource-update placement crashed while rehydrating ready Compute variants concurrently with render
  reads. The rejected run is retained in `budget-final/`. The production fix moves advancement after the existing
  render join and reads current Compute fingerprints first; ready variants are never unnecessarily rehydrated.
- Added `Rendering.PsoRecipeBudget`: requires >=1000 records, checks each frame's processed-record delta against
  the configured budget, fails any native creation failure, and waits for the entire snapshot to be processed.
  `budget-safe/report.json` PASS: 250 frames / 249 GPU frames; exit 0; seen=queued=1000, ready=236, stale=764,
  failed=0, pso_draw_skipped=0. 761 records are deliberately malformed/nonexistent inflation fixtures; additional
  genuine stale records remain diagnostic skips. MaxConcurrentPrewarm=4 and CaptureRecipe=false were tested;
  the user's EngineConfig.json bytes were restored in finally.
- Fixed the existing hot-reload Preview fixture to create its output directory before writing pso_reload.hlsl.
  The previously missing directory caused a 60-second timeout. Rejected report is in `hot-reload/`.
  `hot-reload-final/report.json` PASS: 20 frames / 20 GPU frames, red-to-blue pixel assertions passed, exit 0;
  the blue output was visually inspected. This checkpoint predates only the later Compute synchronization fix
  and the spelling of the new budget config; the final matrix rerun is still pending below.
- Debug full build and Recipe/Key/RecipeCache/PackageBuilder CPU smokes all exited 0. Release full build exited 0;
  final-source Release `release-scene/report.json` PASS: 23 frames / 22 GPU frames, exit 0. No Shader compile
  error, D3D12 ERROR/CORRUPTION or Draw skipped was found. The isolated project reports its initially absent
  optional Library/AssetDatabase.json as three loader errors; these are not hidden or claimed as a clean log.
- Evidence root: `F:/AiluEngine/TestArtifacts/pso-cache/m4/completion-20261026/`. The test project is a copy of
  F:/AiluBuild/AiluTestProj Assets/Config; the original project was not modified. Cold PNG contains the checker
  floor, horizon and geometry. Captures and visual inspection are distinct from live interactive acceptance.
- Existing player-debug CMake cache points to F:/GoogleDrive/AiluEngine. That build was stopped when detected;
  it is NOT current-source acceptance. A new isolated current-checkout player-build/player-artifacts was configured
  and built successfully with ImGui disabled. Its legacy/no-Recipe runtime is still compiling initial DXR variants.
- M4 remains IN_PROGRESS. Final Debug Preview matrix, Player normal close, cold/warm/no-Recipe performance controls,
  REC-08 another GPU/driver, and M1-equivalent performance comparison remain unaccepted at this checkpoint. Do not
  archive the plan or turn historical partial runs into PASS.


### M4 T4.5 final package boundary checkpoint — 2026-10-27

- All final implementation changes now compile in full build-debug and build-release, and the isolated current-source
  ImGui-OFF Player / ShaderPackageGpuAcceptance targets. A transient LNK1201 was resolved after ending only the owned
  test processes that held the original PDB. The source build errors encountered during development were corrected;
  no failed build is counted as acceptance.
- Real strict Cook initially exposed that Recipe URIs are Shader asset URIs (.alasset) while the existing ShaderCook
  catalog uses source URIs (.hlsl/.alcp). The original exact-string filter removed every Recipe. PackageBuilder now
  resolves each authored asset `_file` reference against the same engine/project roots before checking the existing
  catalog. It does not guess matching extensions or alter PackageShaderVariant identity.
- Real runtime inspection exposed two further gaps: optional Recipe validation rejected the whole Player, and default
  capture could rewrite manifest-covered package bytes. ManifestReader stays pure CPU and strict by default; its runtime
  mode discards only an invalid optional Recipe and returns a diagnostic for Player/ResourceMgr to log. All required
  asset/Shader verification is unchanged. Manager package cache initialization defers disk loading until ResourceMgr's
  manifest validation, and package capture/flush never writes to disk. Recipe reads enforce the shared 64MiB bound.
- CPU validation: PsoRecipeCacheSmoke read-only/validated-load/unchanged-file checks PASS. PackageBuilderSmoke verifies
  strict rejection of corrupt payloads plus runtime acceptance without corrupt/missing optional Recipe and PASSes
  without LogMgr initialization. A rejected diagnostic run briefly exposed a logging call in the pure reader; diagnostics
  are now returned as data, not sent through an uninitialized service.
- Normal CLI CPU-only build PASS: `strict-build-mapped-report.json`, build ID `m4-final-package-20261027`, 89 assets,
  79 Shader sources, 437 staged files, Recipe recordCount=476. Published isolated package:
  `F:/AiluEngine/TestArtifacts/pso-cache/m4/completion-20261026/project/Build/strict-pso/`.
  No native Driver Library was staged. The original F:/AiluBuild project/package was not modified.
- Existing ShaderPackageGpuAcceptance PASS (exit 0): real Player initialization, strict Shader mode, two FinalBlit PNGs,
  zero runtime Shader compiles and normal shutdown. `strict-gpu-process.json` proves Recipe SHA-256 unchanged with
  CaptureRecipe=true. `strict-gpu-captures/` preserves the two outputs; `strict-gpu-runtime.log` preserves the fresh log.
  Cold native startup was about 299070ms and remains an unimproved workload; do not call this a fast startup.
- Full GPU fallback matrix also PASSes with the same strict package: `package-missing-recipe/`,
  `package-corrupt-recipe/`, `package-no-recipe-section/`. Each reports exit 0, FinalBlit PNG x2, zero runtime compiles
  and normal shutdown. Corrupt/missing cases log the optional rejection and seen=0. The no-section case leaves a valid
  unreferenced file on disk, proving package initialization does not bypass the manifest and scan it. All manifest,
  Recipe and EngineConfig bytes were restored in finally. This closes the no-Recipe/old manifest-extension boundary;
  the earlier original legacy package (without a Shader catalog) remains a cold-compilation diagnostic, not a PASS.
- Final Debug Preview matrix PASSes ordinary, wireframe, Shader hot-reload red/blue and Compute capture, including
  CaptureRecipe=false with the Recipe file absent. Resize PASSes with 13 frames / 12 GPU frames. Relevant reports:
  preview-matrix-warm/, preview-no-recipe-final/, resize-final/.
- Configured budget=7 / MaxConcurrentPrewarm=4 final-source stress PASSes with 1000 records in 143 frames; default
  budget=4 previously PASSed in 250 frames. The first final Compute-mutation attempt had a missing output directory;
  its stale-compute-final/ report is REJECTED because it reran the unchanged input. The valid rerun in
  `F:/AiluEngine/TestArtifacts/pso-cache/m4/t50-rec5-rerun/` changed all 84 Compute fingerprints and compared
  original `ready=234/stale=766` with mutated `ready=150/stale=850`; both runs drained 1000 records with no draw skip
  or failed Recipe.
- Pure Release Recipe controls PASS with 239 input records: release-clean-cold / warm / no-recipe wall times
  5115 / 5310 / 5297ms; warm native library hits=236, misses=0, ready=99/stale=1 among the first 100 visited Recipe
  records; no-Recipe seen=0. Every sampled draw skip is 0. These individual measurements do not show a startup speedup.
  Earlier mixed Debug/Release history controls are retained as diagnostics because stale history consumed the early
  budget. Cold DXR/native compilation still dominates uncached workloads.
- M1 original fixture was copied and replayed, but the first new run used 320x180 while the original scene capture is
  640x360. `m1-comparison.json` currently records that mismatch and is NOT image-equivalence acceptance. A final same-size
  replay is still required. Historical M1 Debug scene had 153 graphics producers and 19557.0175ms initialization;
  the first M4 replay also has 153 producers and 16080.4551ms initialization, but roots/cache history differ, so no
  causal performance claim is made. M1 already records cold DXR starts of 585600/651026ms; terminated cold diagnostic
  runs are not proof of a hang merely because buffered logs were quiet while the driver compiler was active.
- Current remaining work: interactive `PlayerMain` WM_CLOSE remains unverified because Computer Use state capture was denied for the returned Player windows; same-resource M1/M4 image equivalence is now closed, while performance comparison remains descriptive because Driver/cache history differs; refresh final performance table and diff check.
  REC-08 is strictly SKIP due the one-GPU environment; M4 remains IN_PROGRESS.

### M4 T4.5 Outcome / Acceptance audit — BLOCKED_BY_EXTERNAL_EVIDENCE (2026-10-27)

This is the current evidence boundary. It is intentionally not a `PASSED` outcome and does not authorize M5 or plan archival.

| Case | Current status | Authoritative evidence / limitation |
|---|---|---|
| REC-01 | PASS | `t41-recipe-cpu` CPU roundtrip/Golden and deterministic Recipe/Key smoke; no DX12 device required |
| REC-02 | PASS | `t41-recipe-cpu` malformed/truncated/length/schema rejection and `PsoRecipeSmoke` coverage |
| REC-03 | PASS | `t42-editor-capture` and current Recipe cache records; capture is memory-only and deduplicated before flush |
| REC-04 | PASS | `t43-uri-fix` warm prewarm reports and current `t52-rec10-final-640`; missing entries continue through on-demand creation |
| REC-05 | PASS | `t50-rec5-rerun`: same 1000-record fixture, 84 Compute fingerprints mutated; original `ready=234/stale=766`, mutated `ready=150/stale=850`, failed/draw-skip zero |
| REC-06 | PASS | `t50-rec5-rerun` 1000 records drained in 250/249 frames under the configured budget; Debug/Release CPU coverage also passes |
| REC-07 | PASS | `t44-package-smoke`, strict package validation and current strict no-Recipe Player package; no native Driver Blob is staged |
| REC-08 | SKIP | Current runtime report records `gpu_device_count=1`; no second GPU/Driver host is available, so no cross-device functional claim |
| REC-09 | PARTIAL/PASS by covered boundary | Preview/no-Recipe and strict no-Recipe package acceptance executable normal shutdown pass in `t47-rec9`/`t51-rec9-gpu`/`t61-rec9-gpu-final`; fresh real `PlayerMain` startup reached the scene in `t57-player-main-norecipe`, `t59-player-shutdown-fix`, and PIX-off `t60-player-pix-off`, but all standalone runs timed out before natural exit, so the pre-Shader-catalog historical package and standalone Player lifecycle remain unverified |
| REC-10 | PARTIAL/PASS by covered evidence | Current Debug/Release full builds, fresh CPU smokes, current Debug 640x360 capture, and current-source Release 640x360 capture pass with no new DX12 errors; fair same-resource M1/M4 image comparison is exact (`changed_pixels=0`, RMS/P99=0). Release reports four visible stale Recipe canonical mismatches, `recipe_failed=0`, and `pso_draw_skipped=0`. Performance is measured but descriptive because Driver/cache histories differ; standalone PlayerMain shutdown and Frame Debugger UI remain missing |

Performance evidence currently available:

- M1 historical Debug scene: 153 Graphics producers and 19557.0175 ms initialization; first M4 replay: 153 producers and 16080.4551 ms. Roots, Driver Library state and cache history differ, so this is descriptive only and not a causal speedup claim.
- Release Recipe controls: cold/warm/no-Recipe wall times 5115/5310/5297 ms; warm native-library hits=236 and no-Recipe `recipe_seen=0`; sampled draw skips were zero. These controls do not prove a startup improvement.
- Current Debug 640x360 final capture: 23 CPU / 22 GPU frames; `recipe_seen=237`, `recipe_queued=92`, `recipe_ready=91`, `recipe_stale=1`, `recipe_failed=0`, `pso_draw_skipped=0`; Driver Library `errors=0`, `store_errors=0`.
- Current-source Release 640x360 capture: 21 CPU / 20 GPU frames; initialization `217328.9318 ms`; `recipe_seen=246`, `recipe_queued=84`, `recipe_ready=0`, `recipe_stale=84`, `recipe_failed=0`, `pso_draw_skipped=0`; four stale records were logged as canonical mismatches, with no D3D12 ERROR/CORRUPTION and clean RenderThread/Pipeline Library/DXGI teardown.
- Fair same-resource M1/M4 comparison: both 640x360 FinalBlit captures are 25 CPU / 24 GPU frames at `engine_frame=9`; identical PNG SHA-256 `6B3159FC9A8F70070C734F2B72AE10C231B3B297E86AA2344971A6C905E841E8`, changed pixels=0, RGB RMS=0, P99=0. First order M1→M4 RayTraceGI startup was 107687.5271/102800.1943 ms; a reverse warm paired replay measured 2396.9659/3250.7503 ms. The order-dependent values confirm descriptive evidence only, not a causal speedup claim.
- RayTraceGI single-PSO native microbenchmark using the strict Player package's `PrimaryRay` artifact (`123692` bytecode bytes): no-cache `44.0387 ms`; cache-cold `49.6587 ms` (`load_miss=1`, `store_ok=1`); cache-warm `28.6185 ms` (`load_hit=1`, no native create). Warm cache saved `15.4202 ms` versus no-cache, approximately `35.0%`; cold cache had a `5.6200 ms` / `12.7%` overhead. This is local native PSO evidence, not a full Player A/B claim.
- Current Debug Editor versus strict Player startup sample: Editor `ApplicationInitialize=9010.9163 ms`, batch report passed with 21 CPU / 20 GPU frames; Player `ApplicationInitialize=16249.983 ms` plus `RenderPipelineConstruct=9432.1213 ms`, `OpenScene=37.3153 ms`, `SceneTickAndCamera=1.5178 ms`, total to scene `26369.508 ms`. Editor is about `17.36 s` / `65.8%` lower to its instrumented initialization boundary, but the Editor sample used the isolated project and clean t53 Engine/Res root, while Player used strict t61 package data.

Additional validation ledger:

| 2026-10-27 | T4.5 REC-10 RayTraceGI Compute PSO microbenchmark | Test/RayTraceGIPsoCacheGpuAcceptance.cpp；Test/RunRayTraceGIPsoCacheComparison.ps1；Test/CMakeLists.txt | Added a standalone DX12 microbenchmark that deserializes the packaged `raytrace_gi.hlsl` `PrimaryRay` Compute Artifact and measures direct native creation versus the same machine-local Pipeline Library. It intentionally does not start the full Player, so other feature PSO creation is excluded | Target build and full `cmake --build --preset build-debug` exit 0；runner exit 0；reports `F:\AiluEngine\TestArtifacts\pso-cache\m4\t67-raytrace-gi-pso-cache\comparison-direct\` | Local warm cache is about 35.0% faster for this one PSO, while cold cache is about 12.7% slower; full Player startup/lifecycle and REC-10 causal performance remain open |
| 2026-10-27 | T4.5 REC-10 Editor/Player startup comparison | No production source change；Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Ran current Debug Editor batch with isolated project and clean t53 Engine/Res, then compared its EditorMain initialization timer against the current strict Player t61 log. Editor completed the offscreen test and shutdown normally; timing is kept as a boundary comparison, not a full matched package A/B | Editor exit 0；`F:\AiluEngine\TestArtifacts\pso-cache\m4\t70-editor-startup-package\run\scene-report.json` passed with 21/20 frames；Editor log `ApplicationInitialize=9010.9163 ms`；Player t61 `ApplicationInitialize=16249.983 ms`, `RenderPipelineConstruct=9432.1213 ms`, total scene `26369.508 ms` | Editor sample is about 17.36 s faster to its measured boundary; Feature/resource-root differences remain, so REC-10 causal performance acceptance stays incomplete |

Package/data responsibility audit: Recipe stores portable logical/state/artifact identity; Shader Artifact owns DXIL/Reflection/Root Signature payloads; Driver Library remains machine-local and is not staged. The strict package smoke and Player acceptance both exercised the CPU Manifest boundary without packaging a native Driver Blob.

Commit/working-state audit: no commit was created for this execution; implementation remains in the dirty working tree at HEAD `92b468ea5555eef4e0320f3312c36c3ac4a49cae`. Existing unrelated dirty files were preserved.

Required follow-ups before M4 can be promoted to `PASSED`:

1. Keep the fair M1/M4 image result, but obtain a matched Driver Library/cache-state replay before claiming a causal startup speedup.
2. Obtain a second GPU/Driver host and run REC-08 with the same strict package; current host remains an explicit SKIP.
3. Obtain authorized interactive window-close verification for the standalone `PlayerMain` path, or repair/prove the exact standalone lifecycle timeout with a separately scoped automated run rather than only `ShaderPackageGpuAcceptance`.
4. After those inputs exist, refresh the final performance table and re-run `git diff --check`; do not move this ExecPlan to `completed/` until the acceptance matrix is closed.

### M4 external-evidence block — 2026-10-27

The implementation and all independently runnable CPU/package/Debug/Release capture coverage have been audited. The remaining gates require external state that is unavailable in this environment: a second GPU/Driver host for REC-08, an authorized or separately functioning standalone `PlayerMain` lifecycle proof, and a working Windows screenshot channel for direct `FrameDebuggerWindow` UI interaction. The plan is intentionally not archived and M5 remains locked.

| 2026-10-27 | T4.5 final acceptance audit | Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md | Re-audited README/M4 Acceptance Criteria against current source and evidence. REC-01..REC-07 are independently PASS; REC-08 is an explicit one-GPU SKIP; REC-09 strict package/Preview boundary passes but standalone PlayerMain natural exit remains unverified; REC-10 Debug/Release build, capture, exact same-resource image comparison and no-error runtime evidence pass, while causal performance and Frame Debugger UI remain incomplete. No safe in-scope experiment remains that can produce the missing external evidence on this host | `t41`-`t65` evidence set；current `scene-report.json`/capture manifests；`git diff --check` exit 0；external Recipe restored to SHA-256 `3ABB908A...B005A`；no active Editor/Player process | M4 `BLOCKED_BY_EXTERNAL_EVIDENCE`; do not enter M5 |

### M4 T4.5 terrain texture mipmap experiment — 2026-10-27

The `terrain_color.png` import setting was temporarily changed from `_generate_mipmap=true` to `false` in `ResourceMgr.cpp`, then the Debug build and the same strict `ShaderPackageGpuAcceptance` flow were rerun from an isolated package. The acceptance executable passed with two FinalBlit PNGs, zero runtime ShaderArtifact compiles, and normal shutdown. The source setting was restored to `_generate_mipmap=true` after the measurement; the t71 package preserves the diagnostic variant. This is a diagnostic experiment; it does not close any M4 acceptance criterion.

| 2026-10-27 | T4.5 terrain_color mipmap-off startup control | `Engine/Src/Framework/Common/ResourceMgr.cpp`; `F:/AiluEngine/TestArtifacts/pso-cache/m4/t71-terrain-color-no-mipmap/package/FileAppender_log.txt` | Disabled CPU mipmap generation only for `terrain_color.png` and compared against strict package t61. The terrain log still had a roughly 15-second timestamp gap before `BuildPSOCache`; mipmap-off therefore did not remove the startup stall. The run was slower overall, so this is not a causal regression claim because Driver/cache and run scheduling are not controlled. The source setting was restored to true after the run | `cmake --build --preset build-debug` exit 0 before and after the control；`ShaderPackageGpuAcceptance` exit 0；t71 `ApplicationInitialize=16451.8387 ms`, `RenderPipelineConstruct=9773.3322 ms`, scene reached at `28252.7552 ms`; t61 comparison was `16249.983/9432.1213/26369.508 ms`; captures under `t71-terrain-color-no-mipmap/package/M52Capture/session_1/` | Mipmap generation is not the primary explanation for the Player gap; the remaining wait is likely another initialization JobSystem task or scheduling/contention. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |

| 2026-10-27 | T4.5 second JobSystem::Wait task timing | Temporary diagnostic instrumentation in `Engine/Src/Framework/Common/ResourceMgr.cpp`; `F:/AiluEngine/TestArtifacts/pso-cache/m4/t72-job-timing/package/FileAppender_log.txt` | Timed the 11 ResourceMgr jobs submitted before the second `JobSystem::Wait()`. All nine mesh jobs completed in 2.1–8.6 ms, `terrain_maps` completed in 631.0 ms, while `blue_noise` took 15693.6467 ms. The temporary timing code was removed after the run; no behavior change remains in the source | `cmake --build --preset build-debug` exit 0 with instrumentation；t72 `ShaderPackageGpuAcceptance` exit 0；post-removal `cmake --build --preset build-debug` exit 0；t72 `ApplicationInitialize=17284.4145 ms`, scene reached at `28279.3175 ms` | The approximately 15-second Player initialization gap is the `blue_noise.alasset` job, not `terrain_color.png` or mesh loading. `blue_noise.alasset` requests mipmaps, auto BC7 compression, and a 2048 max size; its source JPEG is 1024x1024 and no packaged runtime texture artifact is present, so the next isolated control is DirectXTex import/mipmap/BC7 compression. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |

| 2026-10-27 | T4.5 blue_noise uncompressed control (invalidated) | `Engine/Src/Framework/Common/ResourceMgr.cpp`; `F:/AiluEngine/TestArtifacts/pso-cache/m4/t73-blue-noise-uncompressed/package/FileAppender_log.txt` | This run changed a `ResourceMgr::Load()` override, but source inspection afterwards proved `TextureAssetHandler::Load()` uses the serialized `.alasset` import setting and ignores that override. The copied t71 package also contained the stale serialized setting, so t73 did not test uncompressed blue_noise | `cmake --build --preset build-debug` and the runtime acceptance both exited 0, but the control variable was not applied | t73 timing must not be used for performance conclusions; the corrected asset-level control is t75 below. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |

| 2026-10-27 | T4.5 blue_noise no-mipmap control (invalidated) | `F:/AiluEngine/TestArtifacts/pso-cache/m4/t74-blue-no-mipmap/package/FileAppender_log.txt`; `Engine/Src/Assets/AssetHandlers.cpp` | This run also changed only the ignored `ResourceMgr::Load()` override and used the stale serialized package asset. The runtime therefore still used the old `.alasset` import setting; t74 is not evidence that mipmap generation was ineffective | `cmake --build --preset build-debug` and the runtime acceptance both exited 0, but the control variable was not applied | t74 timing must not be used for performance conclusions; the corrected asset-level no-mipmap control is t75 below. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |

| 2026-10-27 | T4.5 corrected blue_noise no-mipmap control | `Engine/Res/Textures/blue_noise.alasset`; `Engine/Src/Assets/AssetHandlers.cpp`; `F:/AiluEngine/TestArtifacts/pso-cache/m4/t75-blue-no-mipmap-correct/package/FileAppender_log.txt` | Corrected the experiment to the actual data flow: `TextureAssetHandler::Load()` uses the serialized `.alasset` import setting and ignores the `ResourceMgr::Load()` override used by t73/t74. The source asset was changed to `_generate_mipmap=false`; its existing `_compression=kNone` was retained. The isolated t75 package copied the updated asset and synchronized its manifest size/hash before runtime validation | `cmake --build --preset build-debug` exit 0；initial stale-manifest run was correctly rejected；after manifest synchronization, t75 `ShaderPackageGpuAcceptance` exit 0；t75 `ApplicationInitialize=2368.1219 ms`, `RenderPipelineConstruct=9189.2797 ms`, scene reached at `12416.4291 ms`; two FinalBlit PNGs, zero runtime Shader compiles, normal shutdown | Correct application of the no-mipmap setting removes approximately 13–14 seconds from Player initialization. t73/t74 are invalid controls and must not be used for performance conclusions; t75 is the authoritative texture-import control. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |

| 2026-10-27 | T4.5 Player shader/PSO startup decomposition | `F:/AiluEngine/TestArtifacts/pso-cache/m4/t61-rec9-gpu-final/package/FileAppender_log.txt`; `F:/AiluEngine/TestArtifacts/pso-cache/m4/t75-blue-no-mipmap-correct/package/FileAppender_log.txt`; `Engine/Src/Render/Features/VolumetricClouds.cpp` | Compared strict Player t61 against the corrected t75 after removing the blue_noise mipmap stall. Both runs read 224 packaged shader artifacts and created 88 Compute PSOs. Compute PSO totals were `2129.2683 ms` (t61) and `2216.0901 ms` (t75), with 87 native creations and one driver-cache hit in each. The `raytrace_gi.hlsl` variants alone accounted for `1724.6562/1796.5884 ms`; the RayTraceGI single-PSO cost is therefore not representative of the whole variant set, but it still does not explain the full Player gap. t75 `RenderPipelineConstruct=9189.2797 ms` was dominated by `VolumetricClouds=6581.2319 ms` and `RayTraceGI=1914.3220 ms`; the cloud feature's three noise PSOs totaled only `54.1201 ms`, while its constructor also submits GPU noise work and calls `GenerateMipmap()` on two 3D textures | Package shader reads totaled only `123.674/131.9304 ms`; no shader/PSO A/B difference approaches the removed 13–14 seconds. The remaining Player startup is feature construction/queue synchronization, with VolumetricClouds' explicit GPU work the next narrow target. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |
| 2026-10-27 | T4.5 Editor/Player VolumetricClouds boundary comparison | `F:/AiluEngine/TestArtifacts/pso-cache/m4/t70-editor-startup-package/editor/FileAppender_log.txt`; `F:/AiluEngine/TestArtifacts/pso-cache/m4/t75-blue-no-mipmap-correct/package/FileAppender_log.txt`; `Editor/Src/EditorApp.cpp`; `Player/Src/PlayerApp.cpp` | The same `Renderer` timer reports Editor `VolumetricClouds=344.9135 ms` versus strict Player t75 `6581.2319 ms`, while Editor `RayTraceGI=3814.3116 ms` versus Player `1914.3220 ms`. This is not a pure feature A/B: Editor constructs `CommonRenderPipeline` inside `EditorApp::Initialize`, before its `ApplicationInitialize` timer is logged, whereas Player logs `ApplicationInitialize` first and constructs `RenderPipeline` afterwards. The Editor log also shows the cloud PSOs completing before the cloud feature marker, while Player's marker is reached after the package-side resource/queue work. | Editor `ApplicationInitialize=9010.9163 ms`; Player `ApplicationInitialize=2368.1219 ms` and `RenderPipelineConstruct=9189.2797 ms`; Editor had 89 native Compute PSOs totaling `4103.1075 ms`, Player had 88 Compute PSOs totaling `2216.0901 ms`. The feature timer difference therefore points to initialization ordering/resource readiness or queue synchronization, not a 6.2-second cloud shader compilation difference. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |
| 2026-10-27 | T4.5 VolumetricCloudsPass stage timing | Temporary instrumentation in `Engine/Src/Render/Features/VolumetricClouds.cpp` (removed after run); `F:/AiluEngine/TestArtifacts/pso-cache/m4/t76-cloud-stage-timing/package/FileAppender_log.txt` | Timed each constructor segment in a fresh strict Player package. `weather_map` asset load consumed `6759.0991 ms`; cloud Shader/material load was `14.2115 ms`; compute Shader asset setup was `108.1717 ms`; all 3D/2D noise texture creation, dispatch recording, command submission, mipmap calls and blue_noise lookup were individually below `3 ms` (the largest non-load segment was `2.711 ms`). This isolates the Player cloud stall to `weather_map.alasset` import, not CPU work in the noise setup or PSO creation | Temporary-instrumentation `cmake --build --preset build-debug` passed; t76 `ShaderPackageGpuAcceptance` exit 0 with two FinalBlit PNGs, zero runtime Shader compiles and normal shutdown; post-removal `cmake --build --preset build-debug` passed; t76 `Renderer feature=VolumetricClouds=6887.8473 ms` and `RayTraceGI=2164.2127 ms` | `weather_map.png` is a 1024x1024 PNG; its `.alasset` has `_generate_mipmap=true` and `_compression=kNone`. The next isolated control is to disable only weather_map mipmap generation at the serialized asset boundary, matching the corrected blue_noise experiment. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |
| 2026-10-27 | T4.5 weather_map mipmap-off Player control | `Engine/Res/Textures/weather_map.alasset`; `F:/AiluEngine/TestArtifacts/pso-cache/m4/t77-weather-map-no-mipmap/package/FileAppender_log.txt` | Changed the serialized `weather_map` import setting `_generate_mipmap=true` to `false`; `_compression` was already `kNone` and therefore required no additional source change. The isolated package copied the updated asset and synchronized its manifest size/hash before runtime validation | `cmake --build --preset build-debug` exit 0；t77 `ShaderPackageGpuAcceptance` exit 0 with two FinalBlit PNGs, zero runtime Shader compiles and normal shutdown；t77 `ApplicationInitialize=2062.8992 ms`，`VolumetricClouds=80.2628 ms`，`RenderPipelineConstruct=2394.6971 ms`，scene reached at `6635.3280 ms`；Compute PSO total `1925.7209 ms` across 88 entries | Compared with t76 (`VolumetricClouds=6887.8473 ms`, `RenderPipelineConstruct=9189.2797 ms`, scene `12416.4291 ms`), disabling weather_map mipmap removes about `6.81 s` from cloud construction and `5.78 s` from the measured Player pipeline stage. The remaining startup is now primarily RayTraceGI/other PSO work, not texture import. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |

| 2026-10-27 | T4.5 `BuildProfile.additionalAssets` cooked-texture Player validation | Isolated `F:/AiluEngine/TestArtifacts/pso-cache/m4/t78-additional-assets-project/Config/BuildProfiles.json`; package output `F:/AiluEngine/TestArtifacts/pso-cache/m4/t78-additional-assets-project/Build/windows_development_cooked-mipmap`; no production source change | Added `engine://Textures/weather_map.alasset` and `engine://Textures/blue_noise.alasset` as profile `additionalAssets`; AiluBuild collected/cooked 91/91 assets and staged 439 files. Manifest records both as `cooked-texture-v1` with `RuntimeArtifacts/...artifact`; Player acceptance did not emit raw `weather_map`/`blue_noise` image-import logs, so the runtime followed the manifest payload path while raw runtime-support copies remained present for this first version | AiluBuild exit 0；`ShaderPackageGpuAcceptance` exit 0；two FinalBlit PNGs、zero runtime Shader compiles、normal shutdown；`ApplicationInitialize=2341.8948 ms`，`RenderPipelineConstruct=2171.1781 ms`，`OpenScene=24.0418 ms`，scene reached at `5271.7887 ms`；`VolumetricClouds=73.2700 ms`，`RayTraceGI=1643.9281 ms`；88 Compute PSOs total `1856.6690 ms`（87 native、1 driver-cache）；no D3D12/shader errors | Compared with raw strict t61 (`ApplicationInitialize=16249.983 ms`、`VolumetricClouds=6970.5909 ms`), the cooked texture path removes the observed 10–14 s texture-import stall, but cache/driver history differs so this is a package-path validation plus descriptive timing, not a controlled causal A/B. `kRuntimeInitializationFiles` still stages the original source files; next asset-packaging subtask should remove that duplication and convert remaining direct external loads. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |

| 2026-10-27 | T4.5 RayTraceGI active Compute variant startup reduction | `Engine/Inc/Framework/Interface/IParser.h`; `Engine/Inc/Render/Shader.h`; `Engine/Inc/RHI/DX12/D3DShader.h`; `Engine/Inc/Render/Features/RayTraceGI.h`; `Engine/Src/Assets/AssetHandlers.cpp`; `Engine/Src/Render/Shader.cpp`; `Engine/Src/RHI/DX12/D3DShader.cpp`; `Engine/Src/Render/Features/RayTraceGI.cpp` | Added an explicit `ShaderImportSetting::_defer_compile` opt-in for the RayTraceGI Compute asset. The D3D12 shader no longer hydrates every variant in its constructor; RayTraceGI prepares only the four active kernel variants (`PrimaryRay`, `Denoise`, `BuildEnvironmentWeights`, `BuildEnvironmentCDF`) and rechecks the active keyword variant when settings change. Other variants remain available through the existing `CompileKernelVariant` path; no global lazy-compile behavior was introduced | `cmake --build --preset build-debug` exit 0；`cmake --build --preset build-debug --target ShaderPackageGpuAcceptance` exit 0；cooked-mipmap package acceptance exit 0；two FinalBlit PNGs、zero runtime Shader compiles、normal shutdown、no D3D12/shader errors；new `ApplicationInitialize=2482.3565 ms`，`RenderPipelineConstruct=646.9429 ms`，scene reached at `4044.9031 ms`；`RayTraceGI=90.9971 ms`；`raytrace_gi.hlsl` 4 PSOs / `68.193 ms`；all Compute PSOs 80 / `410.582 ms`（79 native、1 driver-cache） | Against the same package before the change (`RenderPipelineConstruct=2171.1781 ms`、`RayTraceGI=1643.9281 ms`、88 Compute PSOs / `1856.669 ms`), the measured pipeline construction fell about `1.52 s` and scene reach about `1.23 s`. This is a structural same-package comparison; the run still has `persistent=false reason=d3d12_debug_layer`, so it does not claim warm Driver Library performance. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |

| 2026-10-27 | T4.5 ResourceMgr startup wait/external texture timing | `Engine/Src/Framework/Common/ResourceMgr.cpp`; `F:/AiluEngine/TestArtifacts/pso-cache/m4/t78-additional-assets-project/Build/windows_development_cooked-mipmap/FileAppender_log.txt` | Added narrow `StartupTiming` diagnostics around the shader and resource `JobSystem::Wait()` calls and the returning `LoadExternalTexture` overload; no loading order or asset data changed. The same strict cooked-mipmap package still passed Player acceptance | `cmake --build --preset build-debug` exit 0；`cmake --build --preset build-debug --target ShaderPackageGpuAcceptance` exit 0；acceptance exit 0 with two FinalBlit PNGs、zero runtime Shader compiles、normal shutdown、no D3D12/shader errors；`wait=shader_jobs=197.6348 ms`；`ltc_1.dds=0.3342 ms`、`ltc_2.dds=0.2286 ms`、`rgba-noise-medium.png=0.7936 ms`、`terrain_height.png=46.3022 ms`、`terrain_color.png=394.3287 ms`；`wait=resource_jobs=438.693 ms`；font atlas `13.5184 ms`；Player `ApplicationInitialize=2409.892 ms`、`RenderPipelineConstruct=637.9768 ms`、scene reached at `3839.5961 ms` | The opaque `ApplicationInitialize` cost is not Shader Artifact file I/O or the six direct image parsers: the measured waits and external loads account for about `637 ms` of the stage, with the remaining time in ResourceMgr initialization/asset database/JobSystem work. `terrain_color.png` is the largest measured raw import and is a valid next cooked-asset conversion target, but it cannot alone explain the full 2.4 s. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |

| 2026-10-27 | T4.5 Player startup remaining-cost decomposition | `Engine/Src/Framework/Common/Application.cpp`; `Engine/Src/Framework/Common/EngineRuntime.cpp`; `Engine/Src/Framework/Common/ResourceMgr.cpp`; `F:/AiluEngine/TestArtifacts/pso-cache/m4/t78-additional-assets-project/Build/windows_development_terrain-cooked2/FileAppender_log.txt` | Added diagnostic-only stage timers around Application, EngineRuntime and ResourceMgr initialization, then split packaged runtime manifest loading into manifest parse, package setup and asset-record registration. No load order or runtime behavior changed | `cmake --build --preset build-debug` exit 0；`cmake --build --preset build-debug --target ShaderPackageGpuAcceptance` exit 0；acceptance exit 0 with two FinalBlit PNGs、zero runtime Shader compiles、normal shutdown、no D3D12/shader errors；stable run: Application `project_and_config=16.6 ms`、window `222.5 ms`、EngineRuntime `graphics_context=457.8 ms`、ResourceMgr `runtime_manifest=825.9 ms`；manifest parse `716.5 ms`、setup `94.1 ms`、records `13.1 ms`；resource wait `30.4 ms`、PSO cache `77.0 ms`、materials `11.5 ms`、font `29.3 ms`；Player `ApplicationInitialize=1963.4 ms`、`RenderPipelineConstruct=621.3 ms`、scene reached at `3372.3 ms` | The remaining pre-scene cost is now localized: packaged `manifest.json` parsing is the dominant startup item at about `716 ms`, followed by package setup about `94 ms`, graphics-context creation about `458 ms`, and the rest of ResourceMgr work. PSO/material/font and JobSystem waits are not the remaining bottleneck. The next optimization should target manifest parsing/representation or package manifest size/format, not shader PSO creation. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |
| 2026-10-27 | T4.5 detailed manifest and DX12 initialization timing | `Engine/Src/BuildPipeline/PackageManifest.cpp`; `Engine/Src/Render/GraphicsContext.cpp`; `Engine/Src/RHI/DX12/D3DContext.cpp`; `F:/AiluEngine/TestArtifacts/pso-cache/m4/t78-additional-assets-project/Build/windows_development_terrain-cooked2/FileAppender_log.txt` | Added one diagnostic batch covering PackageManifest JSON read, strict shader catalog, PSO recipe validation, asset record/file validation, strict shader links, runtime-support file validation, GraphicsContext pools and D3DContext initialization. No runtime behavior or load order changed | `cmake --build --preset build-debug` exit 0；`cmake --build --preset build-debug --target ShaderPackageGpuAcceptance` exit 0；acceptance exit 0 with two FinalBlit PNGs、zero runtime Shader compiles、normal shutdown、no D3D12/shader errors；manifest `json_read=10.4 ms`、shader catalog `270.1 ms` for 316 files/79 shaders、PSO recipe `20.6 ms`、asset records `151.4 ms` for 93 assets/425 files、strict shader links `38.2 ms`、runtime support `294.7 ms` for 327 files；D3D `LoadPipeline=344.9 ms`；GraphicsContext command pools `32.4 ms`；Player `ApplicationInitialize=1886.4 ms`、`RenderPipelineConstruct=606.0 ms`、scene reached at `3362.0 ms` | The earlier `manifest_parse≈700 ms` is primarily 752 packaged-file hash validations: shader catalog + asset records + runtime support account for about `754 ms`; JSON parsing itself is negligible. D3D12 startup is primarily `LoadPipeline`, not pipeline-cache initialization, FSR, resource creation or PSO manager. The next optimization target is eliminating or deferring redundant runtime file hashing, while preserving strict package integrity validation at build/verification time. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |
| 2026-10-27 | T4.5 Player runtime-fast manifest validation | `Engine/Inc/BuildPipeline/PackageManifest.h`; `Engine/Src/BuildPipeline/PackageManifest.cpp`; `Engine/Src/Framework/Common/ResourceMgr.cpp`; `F:/AiluEngine/TestArtifacts/pso-cache/m4/t78-additional-assets-project/Build/windows_development_terrain-cooked2/FileAppender_log.txt` | Added `EPackageManifestValidationMode::kRuntimeFast` while preserving the existing `Load(..., bool)` strict compatibility overload. Build/Verify remain strict and hash every referenced file; packaged Player uses RuntimeFast, which retains manifest schema, path-safety, strict shader-link and regular-file checks but skips full content hashing. Selected shader artifacts still retain their existing per-load hash validation in `ShaderArtifactCache` | `cmake --build --preset build-debug` exit 0；`cmake --build --preset build-debug --target ShaderPackageGpuAcceptance` exit 0；Player acceptance exit 0 with two FinalBlit PNGs、zero runtime Shader compiles、normal shutdown、no D3D12/shader errors；RuntimeFast manifest `json_read=11.3 ms`、shader catalog `202.4 ms`、PSO recipe `37.9 ms`、asset records `87.2 ms`、strict shader links `62.4 ms`、runtime support `125.5 ms`、total `manifest_parse=528.5 ms`；the same run emitted 216 successful `PackageShaderRead` records | RuntimeFast removes the manifest's full 752-file content-hash pass and reduced the measured manifest-load segment from the previous `786.7 ms` strict run to `528.5 ms`; total Player time is not treated as a controlled A/B because this run had a DX12 `LoadPipeline=587.4 ms` outlier versus the preceding `344.9 ms`. Runtime integrity remains available through strict Build/Verify and selected shader artifact validation. M4 remains `BLOCKED_BY_EXTERNAL_EVIDENCE` |
| 2026-10-27 | T4.5 ExecPlan status consistency audit | `Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/README.md`; `Doc/exec-plans/active/AiluEngine_PSO_Cache_ExecPlan/progress.md` | Synchronized the README's historical status text with the authoritative `progress.md`: M1/M2/M3 are PASSED, M4 is the current milestone and remains `BLOCKED_BY_EXTERNAL_EVIDENCE`; retained the explicit REC-08/09/10 external evidence boundary. No source or runtime behavior changed | `git diff --check` exit 0；no build/runtime run required for documentation-only change | Documentation no longer claims M2–M4 are unstarted; M4 remains blocked and must not advance or be archived |
