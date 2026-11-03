# PrefTest CPU binding replay and recording diagnostics

## Purpose
Reduce CPU work in graphics binding replay after the previous frontend optimization, and identify recording-batch tails and wait/help/yield costs with the same pref_test scene at 12x8.

## Scope / Non-goals
- Replace string-bearing temporary graphics replay resources with compact resolved records, preserving ordered duplicate-slot replay.
- Add recording-batch and targeted JobSystem wait observations through existing frame statistics and read-only automation.
- Keep scheduling, resource validation, PSO identity, rendering workload and GPU lifetime unchanged. Sorting and general JobSystem scheduling changes are follow-up work.

## Architecture constraints
- Recording context owns transient replay storage; snapshot data remains frame-owned and resource handles are resolved at replay.
- Preserve handle/type/data-version validation, native retain/fence protocol, root-signature cache invalidation and binding order.
- Wait still helps execute jobs; join all recording jobs before observing exceptions or submitting native lists. Do not change completion/capture destruction semantics.
- Existing dirty RHI work is preserved. Artifacts: F:/AiluEngine/TestArtifacts/pref-test-cpu-binding-20261103-001.

## Relevant files
- Engine/Inc/Render/GraphicsPipelineStateObject.h
- Engine/Src/RHI/DX12/D3DContext.cpp
- Engine/Inc/RHI/DX12/D3DCommandBuffer.h
- Engine/Inc/RHI/DX12/D3DGraphicsPipelineState.h, Engine/Src/RHI/DX12/D3DGraphicsPipelineState.cpp
- Engine/Inc/Render/RenderingStates.h
- Engine/Inc/Framework/Common/JobSystem.h, Engine/Src/Framework/Common/JobSystem.cpp
- Editor/Src/Automation/AutomationCaptureService.cpp

## Current milestone
Complete: compact graphics replay and targeted recording diagnostics implemented, validated and measured.

## Progress
- Read architecture index, threading and relevant RHI ownership/state/submission contracts; inspected actual replay callers.
- Saved task-start source/layout snapshots and binary hashes. Baseline symbol copy and 60-second capture started.
- The prescribed Doc/exec-plans/TEMPLATE.md is absent; this plan uses the required repository sections directly.
- M1 complete: independent compressed Engine/Editor symbols preserved; baseline 60s (57 polls) and repeat 30s (29 polls) captured with normal exit.
- Compact trivially-copyable replay record replaces PipelineResource only in graphics replay, preserving ordered duplicate slots and all resource checks.
- Added batch execution/queue maxima and sums, join wall time, help execution wall time/count and yield count. Diagnostics use the existing stats owner and ordinary wait scheduling policy.
- Added focused 65-entry duplicate-slot replay and wait capture-release/exception checks to BUSINESS-BRIDGE. RHI dependency guard and targeted diff whitespace check pass.
- Debug Editor and RhiValidation build passed. BUSINESS-BRIDGE PASS, Debug Layer errors=0; compact record is 40 bytes versus previous 88 bytes, ordered duplicates and wait capture-release/exception checks pass.
- CMD-WORKER lifecycle regression is running; develop performance build is running. Compressed only regenerable Debug object/cache files to recover build space without deleting raw evidence.
- CMD-WORKER (2 iterations) and BIND-GRAPHICS-UAV (1 iteration) both PASS with Debug Layer errors=0. The former exercises serial/parallel recording, stop, failure cancellation/recovery and capture ownership; the latter checks actual graphics resource/selector behavior.
- Baseline Editor.exe independently archived before develop relink, with its hash checked against the measured baseline.
- M2 complete: develop Editor build passed with LinkIncremental=false. Actual cache source is this checkout; Debug Layer, PIX and engine CPU profiler are OFF, Tracy on-demand is ON and unconnected.
- First optimized 60-second CPU capture and three-frame GBuffer capture started. No builds/analyzers overlap performance measurement.
- First after 60s/30s captures completed normally. Paired total CPU/frame changes are 16.918 -> 15.377 ms (9.1%) and 15.798 -> 15.706 ms (0.6%); this is not yet stable overall performance evidence.
- Both main CPU profiles parsed with matching PDBs. Added an artifact-script-only BaselineBinary switch, archiving/replaying all four Engine/Editor binary and PDB inputs, to perform an additional old/new 60-second crossover after analysis has stopped.
- M3 complete: additional crossover CPU/frame 16.387 -> 14.795 ms (9.72% lower), throughput 103.99 -> 108.79 fps. All six runs exit=0 with matching binary identities and actual 12x8 dimensions.
- Selected GBuffer old/new three-frame DDS sequences are contiguous and all six files byte-identical. Task-start scene/layout restored exactly; test Editor/RhiValidation processes closed.
- Full report: F:/AiluEngine/TestArtifacts/pref-test-cpu-binding-20261103-001/analysis.md; reproducible numeric summaries in comparison.json, diagnostics.json, validation-summary.json.

## Decision Log
- Preserve vector order and duplicate slots: snapshots append named command CBVs and per-material CBVs after other bindings, so a 32-element array keyed by slot would change behavior.
- Instrument only the recording wait path. Ordinary waits retain the existing scheduling policy.
- User explicitly authorizes develop performance builds; use build-debug for correctness.

## Surprises & Discoveries
- F: initially has about 1.27 GB free; retain raw profiles and independently compressed baseline symbols and monitor build-space requirements.
- Snapshot entries are not limited to 32: multiple CBV entries may target the same slot. The focused regression retains 65 entries and exact replay order.
- Sparse polls contain occasional two additional non-scene commands and one 256-byte material upload in both binaries. Scene draws=1635 and batches=1041 remain fixed; final evidence records the variation instead of asserting every total command/upload count is identical.
- Two 60-second pairs reduce total CPU/frame by about 9%, while the 30-second pair changes only 0.58%; retain run-to-run variation and avoid a fixed overall speedup claim.

## Validation
- Debug Editor/RhiValidation and develop Editor builds pass; RHI public dependency guard errors=0 and targeted diff whitespace check pass.
- BUSINESS-BRIDGE, CMD-WORKER and BIND-GRAPHICS-UAV all PASS with Debug Layer errors=0, GBV OFF and info_queue_poll evidence. Focused replay/wait checks pass, including capture release before future completion and exception propagation.
- Six independent VS2026 CpuUsageLow captures at actual 12x8; no builds/analyzers overlap measurement. All foreground polls false, so this is a stationary background-window workload.
- Selected native DDS GBuffer bytes and contiguous frames match. This is numeric attachment evidence, not complete final-image/live visual acceptance.
- Normal exits, exact scene/layout restoration and old/new crossover binary identities asserted by artifact scripts.

## Outcomes
- Graphics replay records shrink from 88 to 40 bytes, removing unused String/compute state while preserving duplicate slots and resource validation/lifetime.
- Paired total CPU ms/application frame: 16.918 -> 15.377 (9.11%), 15.798 -> 15.706 (0.58%), 16.387 -> 14.795 (9.72%). Throughput changes +2.07%, -0.02%, +4.61%. These are cumulative CPU efficiency observations, not CPU critical-path or fixed FPS gains.
- Current async join means: 1.57–1.70 ms total, 0.74–0.80 ms helping, 0.83–0.89 ms non-help including queue search/yield/scheduling; about 955–993 yields/frame. Six batch wall times sum to 5.75–6.32 ms, longest batch 1.56–1.72 ms, maximum queue-delay mean only 0.044–0.046 ms.
- Typical 7327 resource replay entries, 538 actual root binds and 6789 skipped (92.65% skip). Follow-up priority: attribute the heaviest command group, improve batch tail balance, and evaluate bounded waiting while preserving helping/completion/error semantics; repeat resource preparation/state lookup follows. No scheduler policy or resource-state behavior was changed in this stage.
- Architecture descriptions updated in rhi-dx12.md and threading.md. Existing dirty work and runtime defaults remain preserved.
