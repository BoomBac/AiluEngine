# M2: build and capture real Editors

## Implementation
Build develop/RelWithDebInfo and release/Release Editor targets from this checkout. Preserve their native optimization choices;
provide matching compile/link PDB information for both Editor and Engine. Record any diagnostic-only overrides and source identity.
Use F:/AiluEngine/AiluTestProj/empty.ailuproject with an explicit project://scene/pref_test.almap override unless source inspection
reveals a more appropriate active project. Isolate both user directories and copy identical scene-view camera/window/settings.
Collect two normal Editor scene-rendering runs sequentially, after initialization/prewarm. Prefer fixed warm-up and a bounded 30s steady-state capture.
Verify window/workload progress, target PID/module identities, loaded scene, no device-removal/abnormal exit and nonempty target stacks.

## Tests / Acceptance Criteria
- Both requested Editor targets compile/link and EXE/DLL PDB identities are available.
- Both runs use the same project, scene, camera/settings and explicit capture configuration.
- Each capture is stopped cleanly, task-owned processes are retired, and project/user files are preserved.
- Parsed reports have usable target samples and matching own-module symbols; failures are retained and not called performance data.

## Outcome
Accepted: both builds and 120s-warmed/30s-sampled pref_test Editor runs passed, with matched settings, advancing frames and exit 0.
Startup/failed runs are retained separately. Target/PDB identities, unchanged source hashes and project-session restoration are recorded on F:.
See editor-cpu-comparison.md and progress.md for precise metrics and startup diagnosis.
