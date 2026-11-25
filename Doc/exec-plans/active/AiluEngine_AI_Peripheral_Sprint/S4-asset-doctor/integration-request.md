# S4 integration request

## Current delivery

The standalone Python CLI and reports require no shared CMake, global registration, Engine API or another S-task integration. No shared patch was applied. Independent functional gates cover this standalone tool only; cross-task/production integration remains NOT_RUN.

## Optional future Editor entry

Not requested for implementation in this delivery: the milestone explicitly makes the AssetDoctor panel optional. If a maintainer later chooses a menu entry, its exact owner is `Editor/Src/EditorLayer.cpp` / current global window registration, to be rechecked at that time. It should launch an explicitly project-bound offline CLI or consume an immutable report, apply results on the UI thread and cancel/wait before project switch/window close. No direct worker access to ECS/ResourceMgr. A pending design is not presented as a working panel.

No production registration diff is required now; therefore there is no untested glue patch or rollback risk. Standalone rollback: revert only S4 commits. Proposed later registration would require separate review, B1 Light/Dark native acceptance and full build/adjacent regression before a production integration PASS.
