# Built-in project templates

The normal Editor New Project page reads `templates.json` and presents these entries through the native Dropdown. Empty remains the default.
Every game entry contains the already authored scene, typed assets, source sidecars and original provenance notices. Creation requires no recipe,
sample generator, external worktree, F drive or manual Author step.

| ID | Controls / scope |
| --- | --- |
| `empty` | Empty startup scene |
| `space-shooter` | A/D movement and Space fire; original S5 M0 baseline |
| `top-down-shooter` | A/D movement, Space fire, R restart; health and retained HUD |
| `platformer` | A/D movement, Space jump, R restart; real 2D collision and respawn |
| `first-person` | WASD movement, mouse and Left/Right look, E ray interaction, R restart, Esc pause/release, Enter resume |
| `rendering-showcase` | Original 3D material/lighting composition and keyboard camera viewpoints |
| `rpg` | E interact, Enter accept, Esc decline, I inventory; session-only quest state |
| `ui-showcase` | M opens the retained menu, Enter activates, Tab changes focus, Esc closes |

## Persistence and ownership

`Config/TemplateAssetDatabase.json` is a source-controlled registry seed whose GUID/type/path entries match the persisted typed documents.
`CreateProjectFromTemplate` copies it to the new project's `Library/AssetDatabase.json` before committing the staged project. No Library cache is
shipped or copied. The normal project owner continues to load and maintain that database after creation. New project descriptor GUIDs and engine
provenance are assigned by the existing creation API; the per-project asset GUIDs are preserved so scene references remain valid.
An existing `ProjectSettings.json` seed is validated through the current settings schema and retained byte-for-byte; templates without one get
normal defaults. Naming the new project after its source descriptor, including a Windows case alias, preserves the rewritten descriptor.

The six retained HUD samples persist their widget GUID in the scene and obtain the instance with `ui.get_scene_hud()`. The scene owns that HUD's
lifetime. RPG dialogue and the UI Showcase menu remain independently created/destroyed widgets. Space Shooter retains its original world-space HUD.
First Person requests the engine's relative mouse mode during Play; Esc, focus loss and destruction release it. Enter resumes capture. Mouse delta
uses degrees per pixel without frame-time multiplication, while keyboard turn speed uses frame time. Restart resets yaw/pitch and the physical body.
Only the Interaction Wall collider uses query layer 1; the interaction ray uses mask 2, so looking at the floor cannot activate the switch.
High-frequency First Person observation runs only when `gameplay.has_event_sink()` reports an active acceptance/production probe sink.

The game entries use the standard `windows_development` profile with explicit strict shader and dynamic reference policies. Project assets are
included as explicit roots, together with the existing engine terrain defaults. This is template input closure, not proof that a future code change
or a newly added dynamic path is packaged. Rebuild and verify packages after changing content.

`Notices/` preserves the original S5 README and license/provenance text without relicensing the assets. The local template adaptations do not change
those original sources' authorship or license. Original S5 source is pinned to commit `58928e1210b1d52348a22df3d3371afe88a67faf`. Imported authored
inputs were taken from its recorded M0/M1/M2/M3 authoring projects and the final M4 Platformer/First Person authoring projects. The raw generator
skeletons were not used as completed game content. Historical S5 acceptance does not certify the current integrated binaries.

## Deployment and validation

The Editor uses Engine resources normally. Player development deployment and sealed runtime suites explicitly omit `ProjTemplate`; project games
are cooked from the selected project's assets rather than embedding every built-in game in each runtime.

Run `Test/ProjectTemplateContentCheck.py` for document/registry/source/reference/profile/Git inclusion checks. `LauncherProjectTemplateSmoke` creates
every installed game entry through the public API, checks preflight, the installed registry and all copied asset bytes, and retains existing Empty
transaction/rollback tests. The [S5 integration acceptance record](../../../Doc/exec-plans/completed/AiluEngine_S5_Template_Workflow_Integration/m2-acceptance.md)
contains the native picker, package verification and packaged Player input results.

`Test/ProjectTemplatePlayerMatrix.py prepare` creates all seven projects through `PlayerDeliveryFixture`, publishes each with the current formal
Player suite and strict development profile, then independently verifies each package. Its separate `play` action exercises relocated private
copies using the production probe and foreground-bound SendInput, with private source folders hidden and restored. It checks each sample's
ordinary behavior and captures output; the First Person row additionally measures continuous multi-turn raw mouse input, vertical look, pause/
resume, keyboard turning, restart, physical movement/wall contact and the raycast switch. Scene/script state observations use ordinary gameplay
events and production snapshots, never action overrides. Generated reports keep native synthetic input, physical input and visual review separate.
