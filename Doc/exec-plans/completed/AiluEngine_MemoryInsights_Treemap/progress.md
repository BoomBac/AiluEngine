# Snapshot Object Composition — Progress

## Current Milestone
M3 COMPLETE · 2026-12-01, including user-requested border, category-color and small-group presentation fixes. Original and follow-up acceptance are separated below. Existing dirty master preserved; no commit/push.

## Progress
- Follow-up: replace interleaved centered line boxes with all fills first/native inset borders, assign colors from the full captured category set before filtering, collapse small unselected groups to a labelled clickable group rectangle. Group click clears search and fills the map with every captured object in that type; byte denominators unchanged.
- Follow-up STATIC_PASS: second review caught title-fill border overdraw and table-type drill retaining a subset query; both fixed before compilation. All ordinary borders now follow title fills and close the visible object rectangles below title overlay; table and Treemap type drill both clear query. Focused artifacts: F:/AiluEngine/TestArtifacts/MemoryInsightsTreemap/20261201-02/.
- Follow-up Debug build PASS exit0: one cmake --build --preset build-debug --target Editor invocation; both touched UI cpp files compiled/linked. Engine telemetry unchanged; no redundant smoke rerun. Focused native session now starting; no visual/runtime PASS claimed yet.
- Follow-up initial native attempts retained in02/INITIAL-ATTEMPTS.md: run01 stdin startup EOF (STOPPED/restored), run02 real DockManager::Update2709 access violation immediately after native menu opening, before snapshot operations (FAIL;17 files restored). AddDock used nullable FocusedWindow as its default host, then Update dereferenced a null/non-main map key at ReserveAreas. Saved layout had no external host. Added main-window fallback only at AddDock; no Treemap data change. Necessary build02/native retry follows; do not classify crashed attempt as capture-only failure.
- Follow-up build02 PASS exit0, only DockManager.cpp recompiled and Editor linked. Final native-run03 starting against this binary. No clean or unrelated test reruns.
- Follow-up final native-run03 PASS: four focused cases, five unchanged independent JSON composition checks, actual Dark/Light CPU+GPU image review and native small-group drill.17 backups restored byte-for-byte, Editor exited normally; earlier stopped/crashed runs retained. No unfinished item in requested UI scope.

| Milestone | Gate | Outcome |
| --- | --- | --- |
| M1 Data | STATIC_PASS | Optional bounded CPU object values from existing ResourceMgr loop; owned snapshot data, byte budget and compatible JSON extension |
| M2 Native UI | STATIC_PASS | Two-level Treemap, linked virtual table, drill/Home/search, fixed capture/type denominators, retained A/B views |
| M3 Integration | PASS | Debug build, telemetry smoke24/24, six native cases,18 independent composition checks, three validated A/B exports; actual Light/Dark images |

## Decision Log
- Follow-up colors use separate hue indices from the complete captured type set, not a hash modulo a shared eight-color palette. Search/drill within the capture retain category colors. Small unselected types collapse below120px width or60px height; selecting the type forces expansion and clears search.
- Follow-up category/title fills precede native inset borders. The title remains an overlay; visible object rectangles below it receive complete closed borders, with selection painted last. Narrow type labels rotate rather than inflating byte areas.
- CPU asset payload and GPU logical resources are separate domains. No CPU+GPU grand total, pool backing/capacity or native allocation bytes in object area sums. Official Unity/UE references and reasoning are in README.
- Percent Captured divides by all known bytes in the selected captured domain; Percent In type divides by its original type total. Search changes the visible subtotal/normalized geometry only. All types returns without clearing search.
- Null sizes stay Unavailable/listed without area; known zero sizes have zero area. No inferred class sizes, residency or HTML example data.
- MemoryDebugService remains the entry. Explicit snapshots request at most4096 CPU objects from the existing deduplicated ResourceMgr payload loop; normal quick stats emit no object rows. Existing lock/temp-ref/thread ownership unchanged; no new scanner, sampler or registry.
- Keep eight snapshots/32MiB retained payload cap and existing A/B comparison/export. CPU Object IDs are snapshot-local values, not stable CPU allocation identities. Public native DTO consumers must rebuild.

## Surprises & Discoveries
- CPU allocation records have tags/addresses, not actual asset types. Existing Mesh/Texture payload loop already has the required objects and byte calculations; its optional owned output avoids a second object scanner.
- Original requested TEMPLATE.md is absent; required sections followed directly.
- Build01 compiled Engine and Snapshot, then linked without the new Treemap cpp: CMake had regenerated the VS source list after MSBuild loaded it. Confirmed new file in project/VerifyGlobs. Build02 reloaded the same Debug tree and passed; no source fix, clean or alternate preset.
- One unknown-size test searched Shader and selected a real known Texture2D named shader. Its expect-unknown assertion correctly failed. Raw error remains recorded; precise Ailu::Render::ComputeShader selection subsequently passed with unchanged oracle. This was test targeting, not a product defect.

## Validation
### Original delivery
Artifacts: F:/AiluEngine/TestArtifacts/MemoryInsightsTreemap/20261201-01/; focused native details in RESULT.md and native-run01/result.json.
- M1/M2 reviewed before compilation: bounded owned values, default quick API behavior, null/zero/partial/overflow, lifetime, native single-child hosts and no draw-time sampling. Six pure geometry fixtures checked separately; not claimed as C++ runtime tests.
- Debug build PASS: cmake --build --preset build-debug --target Editor MemoryTelemetrySmoke. Two invocations total, one necessary regenerated-project retry. build-01.log/build-02.log contain evidence.
- MemoryTelemetrySmoke PASS24 checks/0 failures/exit0, once. New checks cover default no-object output and explicit object-output bound; no broad regression/performance matrix.
- Native T01–T06 PASS in one isolated final-binary Editor session.18 independent checks read real exported JSON, without shared product aggregation code. Three A/B exports passed existing Memory Diagnostics ValidateSnapshot for both sides; signed delta matched UI.
- GPU S1:879 records/899117952 logical bytes; texture561452012(62.444756%), buffer337665940(37.555244%). PointShadowMap100663296 bytes shows11.20% captured/17.93% type.
- CPU S1:152 objects/22169304 known payload bytes/94 unknown sizes; Texture2D21602436(97.443005%), Mesh566868(2.556995%). blue_noise4194304 bytes shows18.92% captured/19.42% type.
- Loading actual pref_test scene produced S2 CPU96613456 bytes/230 objects/170 unknown; GPU1016929928 bytes/1064 records. Snapshot/domain switching restores exact totals; group/header/leaf/table selection, Home, search and zero matches passed. Exact ComputeShader24 unknown objects show Unavailable/reason and no invented area.
- Parent inspected actual Dark GPU/CPU and Light GPU/CPU images. Delivery images: native-run01/01_gpu_treemap_dark/session_2/window_0000.png and07_cpu_treemap_light/session_8/window_0000.png.
- Editor PID42320 exited normally, no forced close;17 backed-up files restored byte-for-byte, scene empty/theme Dark restored. No existing user Editor session attached.
- Final Editor SHA256 c134ceee7f375497a5888cbdf11a991da65f20346044a59b4f038f28bfbeedf0. Final tracked diff check and new UI whitespace scan PASS; no ImGui/GPU wait/shared pause/rate setter in new Treemap code.

### Border/color/small-group follow-up
Artifacts: F:/AiluEngine/TestArtifacts/MemoryInsightsTreemap/20261201-02/RESULT.md, INITIAL-ATTEMPTS.md and native-run03/.
- Two incremental build-debug Editor invocations PASS: first UI changes, second necessary AddDock null-host correction after real native crash. Engine DLL unchanged; no redundant telemetry smoke or broad matrix.
- Native four focused cases/five unchanged independent composition checks PASS, no final command errors. Same Menu > Window > Memory Insights opening path succeeds after fallback fix.
- Parent inspected final CPU Dark/Light category views, Dark Mesh drill and GPU Light borders; validation agent also inspected GPU Dark borders. Mesh purple and Texture2D blue are distinct; Mesh keeps its color on drill. Small Mesh strip displays a readable rotated group name without tiny child subdivisions.
- With actual nonempty Ailu::Render:: search, clicking the collapsed Mesh strip clears input and expands all11 captured objects/566868B. Full CPU denominator22169304B stays fixed. Capsule shows0.78% captured/30.65% type, independently matching exported bytes. GPU logical903917880B/879 records also matches export.
- Actual visible tile borders, including fine neighbors and title-adjacent rectangles, are closed in Dark/Light screenshots. No claim that every subpixel-sized record is individually visible; weights remain genuine and no minimum area is inflated.
- Delivery images: native-run03/02_cpu_categories_dark/session_3/window_0000.png,03_cpu_mesh_expanded_dark/session_4/window_0000.png and05_gpu_borders_light/session_6/window_0000.png.
- Final Editor SHA2563fea7311b65ff399255cbb33351b619cd460a5a59a9dda8cd5ce145331c42e76. PID54652 normal exit/no forced close, subsequent process absent;17 backed-up files restored byte-for-byte, zero failures. Theme returned to Dark; no scene changes in focused run. Final diff/whitespace checks PASS.

## Blockers
None.

## Known Follow-ups
- CPU payload covers known retained asset containers only, not all C++ allocations/process RAM. Shader/Material and other missing size interfaces remain Unavailable. GPU logical sizes are not physical residency.
- Object cap/truncation branches reviewed and optional API bound smoke-tested; no4096-object native stress/performance claim.
- Original modulo-palette color collision is addressed by this follow-up; focused native acceptance is recorded separately from the original delivery evidence.

## Outcomes
Native Snapshots now defaults to type/object memory composition while preserving A/B workflows. User can immediately inspect type shares and within-type object shares, drill, search, switch CPU/GPU and snapshots, and inspect genuine missing-size coverage. All requested implementation complete at the acceptance levels above; remaining producer limitations are explicit.
Follow-up completes visible block borders, distinct category colors and labelled small-group full drill; also fixes nullable focused-host creation exposed by native menu validation. No further requested UI item remains.

## Next Step
Task and follow-up complete. Archive with exact validation scope above; no further build/test needed for documentation move. Reopen only for a concrete new issue or requirement.

## Resume Protocol
Read README/progress before modifying. Source is implementation truth; use retained artifacts for exact acceptance scope, do not silently promote known-byte composition into total memory/residency.
