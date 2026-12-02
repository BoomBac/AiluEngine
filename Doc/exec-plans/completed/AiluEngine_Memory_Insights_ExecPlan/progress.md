# Memory Insights — Progress

Tooltip Dock shadow follow-up (2026-12-01) COMPLETE: completed/tooltip-dock-shadow.md records reuse of existing Dock shadow material/shared16px/.26 parameters. One Debug build and3 focused native cases/eight probes PASS, actual Dark/Light images inspected, moved/hidden shadow footprints match background exactly,17-file restoration verified. Evidence F:/AiluEngine/TestArtifacts/MemoryInsightsTooltipShadow/20261201-01/RESULT.md. Prior results below unchanged.

Tooltip positioning follow-up (2026-12-01) COMPLETE: tracked in completed/memory-tooltip-position.md. Native Tooltip follows the cursor instead of large source-control bounds; single Debug build and four focused native checks PASS, actual Light/Dark images and17-file restoration verified. Evidence F:/AiluEngine/TestArtifacts/MemoryInsightsTooltip/20261201-01/RESULT.md. Prior acceptance below is unchanged.

## Current Milestone
M3 · COMPLETE · 2026-12-01. M1–M3 accepted at the scoped static/build/native validation levels below.

## Progress
| Stage | Static gate | Runtime gate | Outcome |
|---|---|---|---|
| M1 Workspace/CPU | STATIC_PASS | RUNTIME_PASS | Native DockWindow, Overview/timed ring, CPU tables/Page/grid/events/live/errors; local pause/rate |
| M2 GPU Explorer | STATIC_PASS | RUNTIME_PASS | Real resource/pool/physical-heap DTOs, filtering/sorting/identity selection, byte-range view and bidirectional navigation |
| M3 Snapshot/Final | STATIC_PASS | RUNTIME_PASS | Bounded immutable A/B captures, signed domain/group/identity diff, availability/coverage and validated JSON export |

## Decision Log
- D001: User explicitly corrected UI to native and authorized deleting the ImGui version. This supersedes the original plan ImGui/ID clauses. Removed AllocatorDebugPanel h/cpp. Entry: native Menu > Window > Memory Insights, reflected MemoryInsightsWindow, stable Dock persistence ID Ailu.MemoryInsightsWindow.
- D002: Reused existing DockWindow/theme/Button/Dropdown/InputBlock/CheckBox/virtual UITableElement/UIRenderer; three small owned CPU/GPU/Snapshot helpers. No new UI framework, dependency, sampler or registry.
- D003: M1/M2 static only, no compile. All builds in M3. Four preset build invocations (one configure-only failure, one first compilation with two type errors, necessary incremental success, one UI-fix incremental success). No clean, alternate preset or broad RHI/performance matrix.
- D004: Existing GPU allocator ledger is merged. All collection uses MemoryDebugService / existing DTO APIs. No DX12 dependency, native lifetime change or GPU wait in panels.
- D005: Pause/rate/visibility gate panel copies only. Shared service Tick moved from OnImguiRender to EditorLayer::OnUpdate. Explicit CPU/Page service wrappers reuse existing locked capture without adding saved snapshots or changing shared pause/rate.
- D006: Page addresses lack generation. Frozen values carry epoch/stale annotations; membership/bin/thread revalidated, explicit page recapture only. Unknown per-page pending/corruption states remain Unavailable. Block-map counts are checked against captured page occupancy before drawing; no guessed Free states.
- D007: Ring600 timestamped samples / markers256. GPU inventory cap8192, extra range cache8192 with Partial/hatched unknown. CPU live display cap8192. Snapshot inventory cap4096; retain max8 /32MiB owned payload. Existing detailed physical allocator DTO is still a full capture; do not build a new selective collector.
- D008: CPU addresses are never stable allocation identities. Complete same-session GPU identities include handle/generation/native version/native ID. Partial inventories cannot prove added/removed. Export is a comparison wrapper containing two Memory Diagnostics snapshot-v1 documents, not a CLI run bundle.

## Surprises & Discoveries
- Initial checkout master ahead38, clean. Git status/diff need --ignore-submodules or explicit paths due inaccessible DirectXTex metadata. No repository Git settings changed.
- CaptureEngineInventory(0) means unlimited; use explicit UI limits.
- Native capture requires startup --automation-grant safe_write,external_effect. Native run01 failed permission preflight before feature checks and restored all backed-up state; corrected driver, no product workaround.
- New reflected window needs normal AiluHeadTool generation before CMake can regenerate missing source outputs. Generated window files were produced by the tool, never manually edited.
- Iterator subtraction at CPU bin/Snapshot history selection resolved to an unsuitable project overload; std::distance fixed C2440 in both locations.
- Native integration found default InputBlock content 'placeholder' hiding GPU resources, and a narrow Heap list squeezing stretch Heap ID column to0. Fixed explicit empty Search content and fixed first Heap column with existing horizontal scroll.
- CPU bitmap mismatch was an initial hypothesis from only the first viewport, not a producer defect: free-list allocation starts at high indices. Scrolling to bottom proved the real Used cells; final count guard preserves the valid map. Earlier suspicion withdrawn.

## Validation
Artifacts: F:/AiluEngine/TestArtifacts/MemoryInsights/20261201-01/. Concise report: report.md. Test project: C:/Users/BoomBac/OneDrive/AiluTestProj/empty.ailuproject.
Native runs:1600x1000 client /96DPI, isolated --editor-user-dir, final binary hashes recorded in each result.json. Actual Light/Dark images opened and reviewed. No pixel-perfect claim.

### Builds
| Attempt | Command/result |
|---|---|
|1|cmake --build --preset build-debug --target Editor MemoryTelemetrySmoke; automatic CMake regeneration failed before C++: missing new gen.h. Ran existing Debug AiluHeadTool successfully.|
|2|Same command; Engine/native GPU compiled, Editor C2440 at two iterator conversions. Corrected to std::distance.|
|3|Same command; PASS exit0, Editor + MemoryTelemetrySmoke.|
|4|cmake --build --preset build-debug --target Editor; PASS exit0. After run02, only native Cpu/Gpu presentation fixes compiled. Engine/smoke unchanged.|

Final Editor SHA256:376c353d11280354ab173b8394e11b49ae1d15e24e3e4104e26ba0775bf482cc.
MemoryTelemetrySmoke:PASS22 checks/0 failures/exit0, one run only; smoke.log and smoke/telemetry_smoke_report.json.
Specific-file diff whitespace and native dependency scans passed; no ImGui, DX12, GPU waits or shared pause/rate setters in Memory Insights source. New files conform to160 columns; generated output retains normal generator format.

### Native V01–V07
| ID | Result | Minimal evidence |
|---|---|---|
|V01|PASS|Real native menu, four tabs, process/allocator/DXGI/heap cards, timed trend and actual Workspace docking.|
|V02|PASS|Arena filter/toggle-clear, Bin64/Page, epoch/stale values, Events/live/filter empty state; final map1022 blocks=92Used+930Free and Block1021 Used64B.|
|V03|PASS|Final initial Search input_text empty,876/876 resources visible without clearing; sort/filter/selection and real Pools. Descriptor-unit handling source-reviewed; this fixture supplied no descriptor row.|
|V04|PASS|Final Heap ID first column visible; real Heap64/allocation614 offset32571392 size18MiB; resource->heap->related resource navigation.|
|V05|PASS|empty->pref_test real scene change, A1/B2. Both exported documents pass existing ValidateSnapshot. Independent integer deltas match UI: commit+573.24MiB, DXGI+261.62MiB, CPU requested+142267192B, inventory867->1063.|
|V06|PASS|Paused sample320.89s frozen; automation stats323.05s with service_paused=false; explicit Refresh323.60s still paused. Close/reopen and continuing Automation checked. Hidden-detail gate also source-reviewed.|
|V07|PASS|Repeated switches/captures and native close/reopen. True S2..S9 history8/8 at2.41MiB with oldest eviction; timeline600/600; no crash in scoped runs. No long stress or performance guarantee.|

Run02 integrated original final build. Run03 FOCUSED_PASS on corrected final Editor rechecked initial GPU query/Heap ID/navigation/CPU map guard and captured final images. Other unaffected integrated checks were not rerun.
All tracked backup items restored successfully after runs01/02/03. Scenes not saved. No test Editor remains running.

### Screenshots
- Final Dark Overview: native-run03/final_overview_dark/session_2/window_0000.png
- Final Heap: native-run03/final_gpu_heap_dark/session_4/window_0000.png
- Final CPU Used block: native-run03/final_cpu_used_block_dark/session_6/window_0000.png
- Final Light Overview: native-run03/final_overview_light/session_7/window_0000.png
- Snapshot A/B: native-run02/11_snapshots_dark/session_12/window_0000.png (Snapshot code unchanged in final scoped repair)
- Snapshot Light: native-run02/15_snapshots_light/session_16/window_0000.png
- JSON: native-run02/Exports/memory_ui_43232_2756973482400_A1_B2_1.json

## Blockers
None. Required implementation and scoped validation complete.

## Known Follow-ups
- Existing detailed GPU snapshot API has no selective heap/cap limit; extra UI caches are capped, but service retains existing full detailed capture semantics.
- Scratch/global tag aggregate interfaces, stable CPU allocation/Page generation, and per-page pending/corrupt block states are unavailable; UI declares coverage. CPU tag aggregation is supported by explicit Snapshot capture.
- Internal/retained native resources can have no inventory owner association; do not infer by names. Physical byte allocations are not actual residency.
- No pixel matrix, long stress, residency tracking or performance benchmark was required/run. No unrelated allocator/Renderer changes made.
- Native Dock layout replaces old ImGui layout by explicit user direction; no ImGui ID migration.

## Outcomes
M1–M3 complete on current master working tree. Old ImGui panel removed. Native Overview/CPU/GPU/Snapshots functional, real telemetry only, export validated, both themes reviewed, required configuration restored. No commit/push requested or performed.
Stable design/usage documented in Doc/architecture/memory-allocation.md and gpu-memory-allocation.md. Plan archived under Doc/exec-plans/completed/AiluEngine_Memory_Insights_ExecPlan after final diff review.

## Resume Protocol
Task complete. Read report.md/progress for evidence and limitations before follow-up. Do not repeat accepted builds/tests unless relevant source changes or a new failure justify it. Preserve user changes and keep future artifacts in a fresh F:/AiluEngine/TestArtifacts task directory.
