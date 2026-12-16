# Gameplay Kit examples

`author.Build(game, repo, "park" | "training")` creates each independent project from an already opened Empty project using ordinary SDK plans, ScriptAsset, InputActionAsset, Prefab and Widget owners. The caller supplies one authoritative game controller per scene. Controllers are plain project-local Lua; no runtime Toolkit/MCP dependency remains.

Park: P creates a facility for 25 credits, R removes it without refund, N selects the next cell, E interacts with a nearby facility, C cancels the visible preview. I attempts an invalid cell, F simulates a failed creation and B attempts an unaffordable purchase. Q orbits, Z zooms, WASD pans. Occupancy is authoritative only for this controller's small grid; this is not general physics collision.

Training: WASD moves a nonphysics actor on XZ, E purchases a training token for 10 credits when near the post, B tries an unaffordable token, Q changes camera heading and Z zooms. Movement refuses physics-driven entities unless the caller supplies a body movement callback. This sample does not claim a physical character controller.

Both start with 100 integer credits, share unmodified versioned camera, interaction and economy modules, and poll existing action state. Borrowed HUD handles are not destroyed by scripts. Input contexts are released by on_destroy. Controller reload explicitly requires stop/restart because M2 scalar migration cannot retain the grid's entity handles; module reload follows the existing restart_required policy. Edit scene authoring remains separate from runtime clone changes.

Use `Tools/GameCreation/tests/run_gameplay_kit.ps1` for owned hidden native acceptance and Cook/relocated standard Player. Evidence must distinguish automated behavior, native key messages, captures and actual image review. This example does not extend the kit's guarantees to general collisions, savegames, navigation or runtime asset persistence.

Capture the current native GameView size. Forced camera resize can omit HUD in the existing Editor capture path; this remains a known limitation. `run_gameplay_kit.ps1 -visual_from <completed-run> ...` captures private project copies at native size.
