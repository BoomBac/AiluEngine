# Built-in project templates

Choose **New Project** in the Editor, select a template and create the project. Use **Open Project** to enter its authored startup scene. Each sample runs from its own Assets and Config folders, including source art, Lua, input bindings and the project asset registry seed.

| Template | What to play | First controls |
| --- | --- | --- |
| Empty | A clean startup scene | Open the scene to begin authoring |
| Space Shooter · Ion Drift | Break enemy formations and defeat the dreadnought | WASD move, Space fire, X nova, Shift focus, R restart |
| Top Down Shooter · Reactor Lockdown | Use cover, aim independently and survive three incursions | WASD move, mouse/left click or arrow keys aim and fire, X bomb, R restart |
| Platformer · Lanternfall | Collect light shards across sky gardens, save at lanterns and reach the final beacon | A/D move, Space jump, Space again for an air jump, R respawn |
| First Person · Reactor 07 | Start the reactor at the console, choose a flank and clear three waves of drones | WASD move, mouse look, E interact, left click fire, 1/2 switch, F reload, Esc/Enter release and resume |
| Rendering Showcase · Aurel | Inspect the kinetic sculpture and compare the response of individual materials | Space/Right next, Left previous, C compare, O orbit, R reset |
| RPG · Willowmere | Cross the village bridges, return a relic and complete the apothecary's side quest | WASD walk, E interact, Enter accept, Esc leave, I inventory |
| UI Showcase · Periapsis | Operate the flight desk, run instruments and file a three-moon Galileo image atlas | Click or use 1–3 to choose a target, M open controls, Tab select, Enter activate, Esc return |

## Continue developing a sample

Open Assets/Scenes/Main.almap to inspect the authored layout. The template's controller is in Assets/Scripts, bindings in Assets/Input and retained UI under Assets/UI. Per-template notices identify local art, adaptations and external sources. The historical S5 baseline used commit `58928e1210b1d52348a22df3d3371afe88a67faf`.

`CreateProjectFromTemplate` gives each project a new descriptor GUID and installs Config/TemplateAssetDatabase.json into Library/AssetDatabase.json. Asset GUIDs stay stable inside the project. Existing valid ProjectSettings are retained. Each game supplies the `windows_development` strict shader and dynamic-reference profile. Register new assets and dependencies when extending a sample.

Scene HUDs are borrowed through `ui.get_scene_hud()`. Independently opened menus and conversations use their own widget instances. Script-only sprite assets are loaded on first assignment. FirstPerson's relative mouse uses raw movement counts and its Escape, focus loss and destruction paths release capture.

## Verify a package

Run Test/ProjectTemplateContentCheck.py to check registry entries, source sidecars and strict profile roots. LauncherProjectTemplateSmoke covers creation, validation and rollback. Test/ProjectTemplatePlayerMatrix.py uses its prepare action to create projects, cook them through AiluBuild, and verify packages. The play action runs relocated standard Players with the source project folders hidden. It records ordinary native input, scene observations, captures and process exits.

See the [packaged playthroughs and visual acceptance](../../../Doc/exec-plans/completed/S5_Game_Template_Quality/acceptance.md) for the redesigned games and the [original integration record](../../../Doc/exec-plans/completed/AiluEngine_S5_Template_Workflow_Integration/m2-acceptance.md) for the earlier S5 samples.
